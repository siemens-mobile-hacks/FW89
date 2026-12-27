/* SPDX-License-Identifier: MIT */
/*
 * enc_rec (services/encode, D140) on the host: a recording whose pictures turn white and whose
 * sound beeps at the same capture times (the events), with an irregular frame rate, sound blocks
 * timestamped late by up to 4 ms, one lost block and sound that starts before the first picture,
 * a cut (a zoom step) at each of the pictures CUTS to CUTS_END,
 * coded with the real AAC encoder (MP4) or as MJPEG and IMA ADPCM (AVI). check_rec.py decodes it
 * with FFmpeg.
 *
 *   recmux OUT.mp4|OUT.avi WIDTH HEIGHT SECONDS DELAY [RIFF_MAX [SOUND_S]]
 *
 * RIFF_MAX: an AVI's RIFF size, smaller than 1000 MiB to test RIFF AVIX extensions (0: that).
 * SOUND_S: the microphone fails after so many seconds, and the pictures go on without sound.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/aacenc.h>
#include <encode/encode.h>

#define RATE  16000
#define BLOCK 320
#define T0    5000000ull /* the capture clock at the first picture */

static const uint64_t events[] = {T0 + 1000000, T0 + 2500000, T0 + 4000000, T0 + 5500000};
#define EVENTS (sizeof(events) / sizeof(events[0]))
#define CUTS     22u
#define CUTS_END 27u

struct scene {
	unsigned w, h, frame;
	bool white;
};

static void pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	const struct scene *s = ctx;
	for (unsigned x = 0; x < s->w; x++) {
		unsigned v = s->white ? 235 : 60 + ((x + 3 * s->frame) * 5 + p * 7) % 64 +
		                                      (((x + 3 * s->frame) / 16 ^ p / 8) & 1) * 40;
		y0[x] = y1[x] = (uint8_t)v;
	}
	memset(cb, 128, s->w / 2);
	memset(cr, 128, s->w / 2);
}

static int write_file(void *ctx, const void *data, size_t n) {
	return fwrite(data, 1, n, ctx) == n ? 0 : -EIO;
}

static int rewrite_file(void *ctx, const void *data, size_t n, uint64_t offset) {
	FILE *f = ctx;
	int ret = fseek(f, (long)offset, SEEK_SET) || fwrite(data, 1, n, f) != n ? -EIO : 0;
	return fseek(f, 0, SEEK_END) ? -EIO : ret;
}

static long aac(void *ctx, const int16_t *pcm, uint8_t *out, size_t cap) {
	return aacenc_frame(ctx, pcm, out, cap);
}

/* The microphone's sample at capture time t_us: quiet noise, a 1 kHz beep for 60 ms at events. */
static int16_t sample(uint64_t t_us, unsigned *seed) {
	*seed = *seed * 1103515245u + 12345u;
	int v = (int)((*seed >> 16) & 255) - 128;
	for (unsigned e = 0; e < EVENTS; e++)
		if (t_us >= events[e] && t_us < events[e] + 60000)
			v += (int)(12000 * sin(2 * M_PI * 1000.0 * (double)(t_us - events[e]) / 1e6));
	return (int16_t)v;
}

int main(int argc, char **argv) {
	if (argc < 6 || argc > 8) {
		fprintf(stderr, "usage: recmux OUT.mp4|OUT.avi WIDTH HEIGHT SECONDS DELAY "
		                "[RIFF_MAX [SOUND_S]]\n");
		return 2;
	}
	size_t len = strlen(argv[1]);
	bool avi = len > 4 && !strcmp(argv[1] + len - 4, ".avi");
	unsigned w = (unsigned)atoi(argv[2]), h = (unsigned)atoi(argv[3]);
	uint64_t end = T0 + (uint64_t)(atof(argv[4]) * 1e6);
	uint64_t mic_end = argc == 8 ? T0 + (uint64_t)(atof(argv[7]) * 1e6) : UINT64_MAX;
	FILE *f = fopen(argv[1], "w+b");
	struct aacenc *e = aacenc_open(RATE, 1, 64000);
	if (!f || !e)
		return 1;
	uint8_t asc[2];
	size_t asc_len = aacenc_config(e, asc);
	struct enc_rec_config c = {.format = avi ? ENC_REC_AVI : ENC_REC_MP4,
	        .quality = 80,
	        .pwrite = rewrite_file,
	        .width = (uint16_t)w,
	        .height = (uint16_t)h,
	        .fps = 15,
	        .qp = 8,
	        .key_ms = 2000,
	        .rate = RATE,
	        .channels = 1,
	        .audio_bitrate = 64000,
	        .audio_config = asc,
	        .audio_config_len = asc_len,
	        .delay = atoi(argv[5]),
	        .aac = aac,
	        .aac_ctx = e,
	        .write = write_file,
	        .ctx = f,
	        .riff_max = argc >= 7 ? (uint32_t)atol(argv[6]) : 0};
	size_t fragment = 256 * 1024, size = enc_rec_work(&c, fragment);
	void *work = malloc(size);
	if (!work)
		return 1;
	struct enc_rec *r;
	int ret = enc_rec_begin(&r, &c, work, size, fragment);
	/* Sound from 0.5 s before the first picture; block 120 is lost. */
	uint64_t sound_t = T0 - 500000;
	unsigned seed = 1, block = 0, jitter = 7, frame = 0;
	int16_t pcm[BLOCK];
	uint64_t t = T0;
	while (!ret && t < end) {
		struct scene s = {w, h, frame, false};
		for (unsigned k = 0; k < EVENTS; k++)
			s.white |= t == events[k];
		struct enc_picture im = {w, h, pair, &s};
		if (frame >= CUTS && frame < CUTS_END)
			enc_rec_cut(r);
		ret = enc_rec_picture(r, &im, t);
		for (; !ret && sound_t + BLOCK * 1000000ull / RATE <= t; block++) {
			for (unsigned i = 0; i < BLOCK; i++)
				pcm[i] = sample(sound_t + i * 1000000ull / RATE, &seed);
			sound_t += BLOCK * 1000000ull / RATE;
			jitter = (jitter * 7 + 3) % 5;
			if (block != 120 && sound_t < mic_end)
				ret = enc_rec_sound(r, pcm, BLOCK, sound_t + jitter * 1000u);
		}
		/* The next picture 70 to 190 ms later, or at the next event. */
		uint64_t next = t + 70000 + (uint64_t)((frame * 37) % 7) * 20000;
		for (unsigned k = 0; k < EVENTS; k++)
			if (events[k] > t && events[k] < next)
				next = events[k];
		t = next;
		frame++;
	}
	if (!ret)
		ret = enc_rec_end(r, t);
	struct enc_rec_stats st;
	enc_rec_get_stats(r, &st);
	printf("recmux: %u pictures (%u key, %u retries, %u dropped), %u sound frames, silence %u, "
	       "cut %u, %llu bytes, %u fragments, %llu ms: %d\n",
	        st.pictures, st.keys, st.retries, st.dropped, st.sound_frames, st.silence, st.cut,
	        (unsigned long long)st.bytes, st.fragments,
	        (unsigned long long)(st.duration_us / 1000), ret);
	printf("cuts %u %u\n", CUTS, CUTS_END);
	for (unsigned k = 0; k < EVENTS; k++)
		printf("event %.3f\n", (double)(events[k] - T0) / 1e6);
	aacenc_close(e);
	free(work);
	if (fclose(f) && !ret)
		ret = -EIO;
	return ret ? 1 : 0;
}
