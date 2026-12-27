/* SPDX-License-Identifier: MIT */
/*
 * The recording-codec comparison's encoder harness: I420 frames in, an elementary stream out,
 * per-frame sizes on stdout and bench_mark() around every frame for an instruction counter.
 *   codecbench CODEC W H FRAMES GOP IN.yuv OUT [key=value...]
 * CODEC: m4v (PacketVideo MPEG-4 Part 2 through enc_m4v; qp, range, hpel), h264 (minih264e
 * through enc_h264; qp, speed), pvavc (PacketVideo H.264; qp, range (0: zero vector only),
 * subpel, deblock),
 * vp8 (libvpx; q, cpu). GOP 1: every frame a key frame; 0: only the first.
 */
#include <errno.h>
#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <encode/encode.h>

#ifdef WITH_PVAVC
#include "avcenc_api.h"
void pvavc_tune(AVCHandle *h, int range);
#endif
#ifdef WITH_VP8
#include "vpx/vp8cx.h"
#include "vpx/vpx_encoder.h"
#endif

void enc_m4v_tune(void *work, int range, int halfpel);

void __attribute__((noinline)) bench_mark(unsigned v) {
	__asm__ volatile("" ::"r"(v) : "memory");
}

static unsigned opt(int argc, char **argv, const char *key, unsigned def) {
	size_t n = strlen(key);
	for (int i = 0; i < argc; i++)
		if (!strncmp(argv[i], key, n) && argv[i][n] == '=')
			return (unsigned)strtoul(argv[i] + n + 1, NULL, 0);
	return def;
}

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

static size_t heap_used(void) {
	struct mallinfo mi = mallinfo();
	return (size_t)mi.uordblks;
}

static double now_s(void) {
	return (double)clock() / CLOCKS_PER_SEC;
}

/* --- PacketVideo H.264 ------------------------------------------------------------------------ */
#ifdef WITH_PVAVC
struct pvavc {
	AVCHandle h;
	AVCEncParams p;
	uint8_t *dpb[32];
	unsigned dpb_n, bound;
	size_t dpb_size;
};

static void *pv_malloc(void *u, int32 size, int attr) {
	(void)u;
	(void)attr;
	return calloc(1, (size_t)size);
}

static void pv_free(void *u, void *p) {
	(void)u;
	free(p);
}

static int pv_dpb_alloc(void *u, uint mbs, uint n) {
	struct pvavc *e = u;
	if (n > 32)
		return 0;
	e->dpb_n = n;
	e->dpb_size = (size_t)mbs * 384;
	return 1;
}

static int pv_bind(void *u, int i, uint8 **yuv) {
	struct pvavc *e = u;
	if (!e->dpb[i]) {
		e->dpb[i] = malloc(e->dpb_size + 4096); /* PV's search reads past the frame */
		e->bound++;
		fprintf(stderr, "dpb frame %d bound (%u, %lu bytes each)\n", i, e->bound,
		        (unsigned long)e->dpb_size);
	}
	*yuv = e->dpb[i];
	return 1;
}

static void pv_unbind(void *u, int i) {
	(void)u;
	(void)i;
}
#endif

int main(int argc, char **argv) {
	if (argc < 8) {
		fprintf(stderr, "usage: codecbench CODEC W H FRAMES GOP IN.yuv OUT [key=value...]\n");
		return 2;
	}
	const char *codec = argv[1];
	unsigned w = (unsigned)atoi(argv[2]), h = (unsigned)atoi(argv[3]);
	unsigned frames = (unsigned)atoi(argv[4]), gop = (unsigned)atoi(argv[5]);
	int oc = argc - 8;
	char **ov = argv + 8;
	size_t fs = (size_t)w * h * 3 / 2;
	FILE *in = fopen(argv[6], "rb"), *out = fopen(argv[7], "wb");
	if (!in || !out) {
		fprintf(stderr, "cannot open files\n");
		return 1;
	}
	uint8_t *yuv = malloc(fs), *buf = malloc(256 * 1024);
	size_t cap = 256 * 1024;
	size_t heap0 = heap_used();
	bool m4v = !strcmp(codec, "m4v"), h264 = !strcmp(codec, "h264");
	bool pvavc = !strcmp(codec, "pvavc"), vp8 = !strcmp(codec, "vp8");
	void *work = NULL;
	unsigned qp = opt(oc, ov, "qp", m4v ? 8 : 30);
	if (m4v) {
		work = malloc(enc_m4v_work(w, h));
		if (enc_m4v_init(work, NULL, 0, w, h))
			return 1;
		enc_m4v_tune(work, (int)opt(oc, ov, "range", 16), (int)opt(oc, ov, "hpel", 1));
		size_t n = enc_m4v_config(work, buf);
		fwrite(buf, 1, n, out);
	} else if (h264) {
		work = malloc(enc_h264_work(w, h));
		if (enc_h264_init(work, w, h))
			return 1;
	}
#ifdef WITH_PVAVC
	struct pvavc *pv = NULL;
	if (pvavc) {
		pv = calloc(1, sizeof(*pv));
		pv->h.userData = pv;
		pv->h.CBAVC_DPBAlloc = pv_dpb_alloc;
		pv->h.CBAVC_FrameBind = pv_bind;
		pv->h.CBAVC_FrameUnbind = pv_unbind;
		pv->h.CBAVC_Malloc = pv_malloc;
		pv->h.CBAVC_Free = pv_free;
		AVCEncParams *p = &pv->p;
		p->profile = AVC_BASELINE;
		p->level = (AVCLevel)opt(oc, ov, "level", w * h > 176 * 144 ? AVC_LEVEL2 : AVC_LEVEL1_2);
		p->width = (int)w;
		p->height = (int)h;
		p->poc_type = 2;
		p->log2_max_poc_lsb_minus_4 = 12;
		p->num_ref_frame = 1;
		p->num_slice_group = 1;
		p->db_filter = AVC_ON;
		p->disable_db_idc = opt(oc, ov, "deblock", 1) ? 0 : 1;
		p->auto_scd = AVC_OFF;
		p->idr_period = gop == 1 ? 0 : gop ? (int)gop - 1 : -1;
		p->fullsearch = AVC_OFF;
		p->search_range = 16;
		p->sub_pel = opt(oc, ov, "subpel", 0) ? AVC_ON : AVC_OFF;
		p->submb_pred = AVC_OFF;
		p->rdopt_mode = AVC_OFF;
		p->rate_control = AVC_OFF;
		p->initQP = (int)qp;
		p->bitrate = 384000;
		p->CPB_size = 384000;
		p->init_CBP_removal_delay = 1600;
		p->frame_rate = 15000;
		p->out_of_band_param_set = AVC_ON;
		p->use_overrun_buffer = AVC_OFF;
		int st = PVAVCEncInitialize(&pv->h, p, NULL, NULL);
		if (st != AVCENC_SUCCESS) {
			fprintf(stderr, "PVAVCEncInitialize %d\n", st);
			return 1;
		}
		pvavc_tune(&pv->h, (int)opt(oc, ov, "range", 16));
		for (;;) {
			uint n = (uint)cap - 4;
			int type;
			memcpy(buf, "\0\0\0\1", 4);
			if (PVAVCEncodeNAL(&pv->h, buf + 4, &n, &type) != AVCENC_SUCCESS)
				break;
			fwrite(buf, 1, n + 4, out);
		}
	}
#endif
#ifdef WITH_VP8
	vpx_codec_ctx_t vc;
	vpx_image_t img;
	if (vp8) {
		vpx_codec_enc_cfg_t c;
		vpx_codec_enc_config_default(vpx_codec_vp8_cx(), &c, 0);
		c.g_w = w;
		c.g_h = h;
		c.g_timebase.num = 1;
		c.g_timebase.den = 15;
		c.g_threads = 1;
		c.g_lag_in_frames = 0;
		c.g_pass = VPX_RC_ONE_PASS;
		c.rc_end_usage = VPX_Q;
		c.rc_min_quantizer = c.rc_max_quantizer = opt(oc, ov, "q", 30);
		c.rc_dropframe_thresh = 0;
		c.kf_mode = VPX_KF_DISABLED;
		if (vpx_codec_enc_init(&vc, vpx_codec_vp8_cx(), &c, 0))
			return 1;
		vpx_codec_control(&vc, VP8E_SET_CPUUSED, -(int)opt(oc, ov, "cpu", 16));
		vpx_codec_control(&vc, VP8E_SET_CQ_LEVEL, (int)opt(oc, ov, "q", 30));
		vpx_codec_control(&vc, VP8E_SET_NOISE_SENSITIVITY, 0);
		vpx_codec_control(&vc, VP8E_SET_STATIC_THRESHOLD, (int)opt(oc, ov, "static", 0));
		vpx_img_wrap(&img, VPX_IMG_FMT_I420, w, h, 1, yuv);
		/* IVF header */
		uint8_t hd[32] = {'D', 'K', 'I', 'F', 0, 0, 32, 0, 'V', 'P', '8', '0'};
		hd[12] = (uint8_t)w;
		hd[13] = (uint8_t)(w >> 8);
		hd[14] = (uint8_t)h;
		hd[15] = (uint8_t)(h >> 8);
		hd[16] = 15;
		hd[20] = 1;
		hd[24] = (uint8_t)frames;
		fwrite(hd, 1, 32, out);
	}
#endif
	size_t heap_init = heap_used() - heap0;
	(void)pvavc;
	(void)vp8;
	unsigned long total = 0, keybytes = 0, keys = 0;
	double t_enc = 0;
	for (unsigned i = 0; i < frames; i++) {
		if (fread(yuv, 1, fs, in) != fs)
			break;
		struct i420 f = {yuv, w, h};
		struct enc_picture im = {w, h, i420_pair, &f};
		bool key = i == 0 || (gop && i % gop == 0);
		long n = -1;
		bool iskey = key;
		bench_mark(2 * i);
		double t0 = now_s();
		if (m4v) {
			struct enc_m4v_stats s;
			n = enc_m4v_vop(work, &im, i * 1000 / 15, key, qp, buf, cap, &s);
			iskey = s.key;
		} else if (h264) {
			n = enc_h264_frame(work, &im, key, qp, opt(oc, ov, "speed", 10), buf, cap);
			if (i == 0) {
				/* the avcC's SPS and PPS as Annex B, then the frame's NALs */
				uint8_t cfg[ENC_H264_CONFIG_MAX];
				size_t cn = enc_h264_config(work, cfg);
				unsigned sl = (unsigned)cfg[6] << 8 | cfg[7];
				fwrite("\0\0\0\1", 1, 4, out);
				fwrite(cfg + 8, 1, sl, out);
				fwrite("\0\0\0\1", 1, 4, out);
				fwrite(cfg + 8 + sl + 3, 1, cn - 8 - sl - 3, out);
			}
			for (long k = 0; n > 0 && k < n;) {
				unsigned len = (unsigned)buf[k] << 24 | buf[k + 1] << 16 | buf[k + 2] << 8 |
				               buf[k + 3];
				buf[k] = buf[k + 1] = buf[k + 2] = 0;
				buf[k + 3] = 1;
				k += 4 + len;
			}
		}
#ifdef WITH_PVAVC
		else if (pvavc) {
			AVCFrameIO io;
			memset(&io, 0, sizeof(io));
			io.YCbCr[0] = yuv;
			io.YCbCr[1] = yuv + w * h;
			io.YCbCr[2] = yuv + w * h * 5 / 4;
			io.pitch = (int)w;
			io.height = (int)h;
			io.coding_timestamp = i * 1000 / 15;
			io.disp_order = i;
			int st = PVAVCEncSetInput(&pv->h, &io);
			iskey = st == AVCENC_NEW_IDR || i == 0;
			if (st != AVCENC_SUCCESS && st != AVCENC_NEW_IDR) {
				fprintf(stderr, "SetInput %d at %u\n", st, i);
				return 1;
			}
			n = 0;
			for (;;) {
				uint m = (uint)(cap - (size_t)n - 4);
				int type;
				memcpy(buf + n, "\0\0\0\1", 4);
				st = PVAVCEncodeNAL(&pv->h, buf + n + 4, &m, &type);
				if (st != AVCENC_SUCCESS && st != AVCENC_PICTURE_READY) {
					fprintf(stderr, "EncodeNAL %d at %u\n", st, i);
					return 1;
				}
				n += 4 + m;
				if (st == AVCENC_PICTURE_READY)
					break;
			}
			AVCFrameIO rec;
			if (PVAVCEncGetRecon(&pv->h, &rec) == AVCENC_SUCCESS)
				PVAVCEncReleaseRecon(&pv->h, &rec);
		}
#endif
#ifdef WITH_VP8
		else if (vp8) {
			if (vpx_codec_encode(&vc, &img, i, 1, key ? VPX_EFLAG_FORCE_KF : 0,
			            VPX_DL_REALTIME))
				return 1;
			const vpx_codec_cx_pkt_t *pkt;
			vpx_codec_iter_t it = NULL;
			n = 0;
			while ((pkt = vpx_codec_get_cx_data(&vc, &it)))
				if (pkt->kind == VPX_CODEC_CX_FRAME_PKT) {
					uint32_t sz = (uint32_t)pkt->data.frame.sz;
					uint8_t fh[12] = {(uint8_t)sz, (uint8_t)(sz >> 8), (uint8_t)(sz >> 16),
					        (uint8_t)(sz >> 24), (uint8_t)i};
					memcpy(buf + n, fh, 12);
					memcpy(buf + n + 12, pkt->data.frame.buf, sz);
					n += 12 + sz;
					iskey = pkt->data.frame.flags & VPX_FRAME_IS_KEY;
				}
		}
#endif
		t_enc += now_s() - t0;
		bench_mark(2 * i + 1);
		if (n < 0) {
			fprintf(stderr, "encode failed %ld at %u\n", n, i);
			return 1;
		}
		fwrite(buf, 1, (size_t)n, out);
		long payload = vp8 ? n - 12 : n;
		printf("frame %u %s %ld\n", i, iskey ? "I" : "P", payload);
		total += (unsigned long)payload;
		if (iskey) {
			keys++;
			keybytes += (unsigned long)payload;
		}
	}
	printf("total %lu keys %lu keybytes %lu heap %lu peak %lu host_ms %.3f\n", total, keys,
	        keybytes, (unsigned long)heap_init, (unsigned long)mallinfo().arena,
	        t_enc * 1000 / frames);
	fclose(out);
	return 0;
}
