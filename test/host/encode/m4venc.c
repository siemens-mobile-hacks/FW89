/* SPDX-License-Identifier: MIT */
/* Encodes raw I420 frames with enc_m4v (or enc_h264 with --h264=SPEED, QP then H.264's) into an
   MP4 with enc_mp4, for check_m4v.py; writes enc_m4v's own reconstruction too:
     m4venc [--h264=SPEED] [--cap=BYTES] IN.yuv W H FPS FRAMES QP GOP OUT.mp4 RECON.yuv [AUDIO.aac]
   --cap limits each VOP as the recorder's buffers do: a VOP that doesn't fit is coded again with
   twice the quantiser, as services/encode's recorder does. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <encode/encode.h>

#define FAST 8192u /* the phone's data TCM */

static int out(void *ctx, const void *data, size_t n) {
	return fwrite(data, 1, n, ctx) == n ? 0 : -5;
}

/* An I420 frame as a picture source. */
struct i420 {
	const uint8_t *yuv;
	unsigned w, h;
};

static void i420_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	const struct i420 *f = ctx;
	const uint8_t *u = f->yuv + f->w * f->h, *v = u + f->w * f->h / 4;
	memcpy(y0, f->yuv + 2 * p * f->w, f->w);
	memcpy(y1, f->yuv + (2 * p + 1) * f->w, f->w);
	memcpy(cb, u + p * (f->w / 2), f->w / 2);
	memcpy(cr, v + p * (f->w / 2), f->w / 2);
}

static uint8_t *slurp(const char *path, size_t *n) {
	FILE *f = fopen(path, "rb");
	assert(f);
	fseek(f, 0, SEEK_END);
	*n = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *d = malloc(*n);
	assert(d && fread(d, 1, *n, f) == *n);
	fclose(f);
	return d;
}

int main(int argc, char **argv) {
	int speed = -1;
	if (argc > 1 && !strncmp(argv[1], "--h264=", 7)) {
		speed = atoi(argv[1] + 7);
		argv++;
		argc--;
	}
	size_t vop_cap = 256 * 1024;
	if (argc > 1 && !strncmp(argv[1], "--cap=", 6)) {
		vop_cap = (size_t)atol(argv[1] + 6);
		argv++;
		argc--;
	}
	bool h264 = speed >= 0;
	assert(argc == 10 || argc == 11);
	unsigned w = (unsigned)atoi(argv[2]), h = (unsigned)atoi(argv[3]);
	unsigned fps = (unsigned)atoi(argv[4]), frames = (unsigned)atoi(argv[5]);
	unsigned qp = (unsigned)atoi(argv[6]), gop = (unsigned)atoi(argv[7]);
	FILE *in = fopen(argv[1], "rb"), *mp4 = fopen(argv[8], "wb"), *rec = fopen(argv[9], "wb");
	assert(in && mp4 && rec);
	size_t an = 0;
	uint8_t *a = argc == 11 ? slurp(argv[10], &an) : NULL;
	size_t frame = (size_t)w * h * 3 / 2;
	uint8_t *yuv = malloc(frame), *vop = malloc(256 * 1024);
	void *work = malloc(h264 ? enc_h264_work(w, h) : enc_m4v_work(w, h));
	void *fast = malloc(FAST);
	assert(yuv && vop && work && fast);
	assert(!(h264 ? enc_h264_init(work, w, h) : enc_m4v_init(work, fast, FAST, w, h)));
	uint8_t config[ENC_H264_CONFIG_MAX];
	size_t config_len = 0;
	long first = 0;
	struct i420 src = {yuv, w, h};
	struct enc_picture im = {w, h, i420_pair, &src};
	if (h264) {
		/* the avcC comes with the first frame: code it before the MP4's header */
		assert(fread(yuv, 1, frame, in) == frame);
		first = enc_h264_frame(work, &im, true, qp, (unsigned)speed, vop, 256 * 1024);
		assert(first > 0);
		config_len = enc_h264_config(work, config);
	} else {
		config_len = enc_m4v_config(work, config);
	}
	uint8_t asc[2] = {0};
	static const unsigned rates[] = {
	        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
	if (a) {
		unsigned profile = (a[2] >> 6) + 1, rate = (a[2] >> 2) & 15;
		unsigned ch = (a[2] & 1) << 2 | a[3] >> 6;
		asc[0] = (uint8_t)(profile << 3 | rate >> 1);
		asc[1] = (uint8_t)((rate & 1) << 7 | ch << 3);
	}
	struct enc_mp4_config c = {(uint16_t)w, (uint16_t)h, (uint16_t)fps, 1000000, config, config_len,
	        a != NULL, a ? rates[(a[2] >> 2) & 15] : 0, 32000, 1, asc, 2, h264};
	static struct enc_mp4 m;
	size_t cap = 512 * 1024;
	uint8_t *buf = malloc(cap);
	assert(!enc_mp4_begin(&m, &c, out, mp4, buf, cap));
	size_t ai = 0, total = 0;
	uint64_t at = 0;
	double ms = 0, worst = 0;
	unsigned keys = 0, intra = 0, inter = 0, skipped = 0, retries = 0;
	for (unsigned i = 0; i < frames; i++) {
		if (!h264 || i)
			assert(fread(yuv, 1, frame, in) == frame);
		bool key = (gop && i % gop == 0) || !i;
		struct enc_m4v_stats st = {0, 0, 0, 0, 0, key};
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		long n;
		if (!h264) {
			for (unsigned q = qp;; q = q * 2 > 31 ? 31 : q * 2, retries++) {
				n = enc_m4v_vop(work, &im, i * 1000u / fps, key, q, vop, vop_cap, &st);
				if (n != -ENOSPC || q == 31)
					break;
			}
		} else {
			n = i ? enc_h264_frame(work, &im, key, qp, (unsigned)speed, vop, 256 * 1024) : first;
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double d = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
		ms += d;
		worst = d > worst ? d : worst;
		assert(n > 0);
		total += (size_t)n;
		keys += st.key;
		intra += st.intra;
		inter += st.inter;
		skipped += st.skipped;
		assert(!enc_mp4_video(&m, vop, (size_t)n, ENC_MP4_VIDEO_TIMESCALE / fps, st.key));
		if (!h264) {
			uint8_t *ry, *rcb, *rcr;
			enc_m4v_reference(work, &ry, &rcb, &rcr);
			fwrite(ry, 1, (size_t)w * h, rec);
			fwrite(rcb, 1, (size_t)w * h / 4, rec);
			fwrite(rcr, 1, (size_t)w * h / 4, rec);
		}
		uint64_t vt = (uint64_t)(i + 1) * ENC_MP4_VIDEO_TIMESCALE / fps;
		while (a && ai + 7 <= an && at * ENC_MP4_VIDEO_TIMESCALE < vt * c.sample_rate) {
			size_t len = (size_t)(a[ai + 3] & 3) << 11 | (size_t)a[ai + 4] << 3 | a[ai + 5] >> 5;
			size_t head = (a[ai + 1] & 1) ? 7 : 9;
			assert(len > head && ai + len <= an);
			assert(!enc_mp4_audio(&m, a + ai + head, len - head, 1024));
			at += 1024;
			ai += len;
		}
	}
	assert(!enc_mp4_flush(&m));
	fclose(mp4);
	fclose(rec);
	fclose(in);
	printf("m4venc: %u frames, %u key, %zu bytes (%.0f kbit/s), macroblocks %u intra %u inter %u "
	       "skipped, %u retries, %.2f ms a frame (worst %.2f)\n",
	        frames, keys, total, total * 8.0 * fps / frames / 1000, intra, inter, skipped, retries,
	        ms / frames, worst);
	free(yuv);
	free(vop);
	free(work);
	free(fast);
	free(buf);
	free(a);
	return 0;
}
