/* SPDX-License-Identifier: MIT */
/*
 * H.264 Constrained Baseline through minih264e (third_party/minih264, CC0): the picture is read
 * into a planar buffer, coded at a fixed QP, and its Annex B output turned into the 4-byte
 * length-prefixed NAL units an MP4 avc1 track holds. SPS and PPS are kept for the avcC record.
 */
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <encode/encode.h>

/* minih264e's __arm__ code needs ARMv6 (usad8, sadd16); the ARM926 is ARMv5TE. */
#undef __arm__
#undef CODE /* NuttX's, which minih264e defines for itself */
#define MINIH264_IMPLEMENTATION
#define H264E_MAX_THREADS 0
#define H264E_SVC_API     0
#include "minih264e.h"

#define PARAM_SET_MAX 48

struct state {
	unsigned w, h;
	H264E_persist_t *persist;
	H264E_scratch_t *scratch;
	uint8_t *y, *cb, *cr;
	uint8_t sps[PARAM_SET_MAX], pps[PARAM_SET_MAX];
	uint8_t sps_len, pps_len;
	bool started;
};

static size_t align8(size_t n) {
	return (n + 7) & ~(size_t)7;
}

static void params(H264E_create_param_t *p, unsigned w, unsigned h) {
	memset(p, 0, sizeof(*p));
	p->width = (int)w;
	p->height = (int)h;
	p->gop = 0; /* the caller asks for key frames */
}

static bool sizes(unsigned w, unsigned h, int *persist, int *scratch) {
	H264E_create_param_t p;
	if (!w || !h || w % 16 || h % 16)
		return false;
	params(&p, w, h);
	return !H264E_sizeof(&p, persist, scratch);
}

size_t enc_h264_work(unsigned width, unsigned height) {
	int persist, scratch;
	if (!sizes(width, height, &persist, &scratch))
		return 0;
	return 8 + align8(sizeof(struct state)) + align8((size_t)persist) + align8((size_t)scratch) +
	       align8((size_t)width * height * 3 / 2);
}

static struct state *get(void *work) {
	return (struct state *)(((uintptr_t)work + 7) & ~(uintptr_t)7);
}

int enc_h264_init(void *work, unsigned width, unsigned height) {
	int persist, scratch;
	if (!sizes(width, height, &persist, &scratch))
		return -EINVAL;
	struct state *s = get(work);
	memset(s, 0, sizeof(*s));
	s->w = width;
	s->h = height;
	uint8_t *p = (uint8_t *)s + align8(sizeof(*s));
	s->persist = (H264E_persist_t *)p;
	p += align8((size_t)persist);
	s->scratch = (H264E_scratch_t *)p;
	p += align8((size_t)scratch);
	s->y = p;
	s->cb = p + (size_t)width * height;
	s->cr = s->cb + (size_t)width * height / 4;
	H264E_create_param_t c;
	params(&c, width, height);
	return H264E_init(s->persist, &c) ? -EINVAL : 0;
}

size_t enc_h264_config(void *work, uint8_t *out) {
	const struct state *s = get(work);
	if (!s->sps_len || !s->pps_len)
		return 0;
	uint8_t *o = out;
	*o++ = 1;
	*o++ = s->sps[1]; /* profile, compatibility and level from the SPS */
	*o++ = s->sps[2];
	*o++ = s->sps[3];
	*o++ = 0xff; /* 4-byte lengths */
	*o++ = 0xe1; /* one SPS */
	*o++ = 0;
	*o++ = s->sps_len;
	memcpy(o, s->sps, s->sps_len);
	o += s->sps_len;
	*o++ = 1;
	*o++ = 0;
	*o++ = s->pps_len;
	memcpy(o, s->pps, s->pps_len);
	o += s->pps_len;
	return (size_t)(o - out);
}

/* The next NAL unit of an Annex B stream at *pos: its start and length. */
static bool next_nal(const uint8_t *d, size_t n, size_t *pos, const uint8_t **nal, size_t *len) {
	size_t i = *pos;
	while (i + 3 <= n && !(d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1))
		i++;
	if (i + 3 > n)
		return false;
	size_t start = i + 3, j = start;
	while (j + 3 <= n && !(d[j] == 0 && d[j + 1] == 0 && (d[j + 2] == 1 || d[j + 2] == 0)))
		j++;
	if (j + 3 > n)
		j = n;
	*nal = d + start;
	*len = j - start;
	*pos = j;
	return true;
}

long enc_h264_frame(void *work, const struct enc_picture *im, bool key, unsigned qp, unsigned speed,
        uint8_t *out, size_t cap) {
	struct state *s = get(work);
	if (im->width != s->w || im->height != s->h || qp < 10 || qp > 51 || speed > 10)
		return -EINVAL;
	for (unsigned p = 0; p < s->h / 2; p++)
		im->pair(im->ctx, p, s->y + 2 * p * s->w, s->y + (2 * p + 1) * s->w, s->cb + p * (s->w / 2),
		        s->cr + p * (s->w / 2));
	H264E_run_param_t rp;
	memset(&rp, 0, sizeof(rp));
	rp.encode_speed = (int)speed;
	rp.frame_type = key || !s->started ? H264E_FRAME_TYPE_KEY : H264E_FRAME_TYPE_P;
	rp.qp_min = rp.qp_max = (int)qp;
	rp.desired_frame_bytes = (int)(s->w * s->h);
	H264E_io_yuv_t yuv = {{s->y, s->cb, s->cr}, {(int)s->w, (int)s->w / 2, (int)s->w / 2}};
	uint8_t *coded;
	int size;
	if (H264E_encode(s->persist, s->scratch, &rp, &yuv, &coded, &size))
		return -EIO;
	s->started = true;
	size_t pos = 0, len, used = 0;
	const uint8_t *nal;
	while (next_nal(coded, (size_t)size, &pos, &nal, &len)) {
		unsigned type = len ? nal[0] & 0x1f : 0;
		if ((type == 7 || type == 8) && len <= PARAM_SET_MAX) {
			memcpy(type == 7 ? s->sps : s->pps, nal, len);
			*(type == 7 ? &s->sps_len : &s->pps_len) = (uint8_t)len;
			continue;
		}
		if (!len)
			continue;
		if (used + 4 + len > cap) {
			s->started = false; /* the next frame is a key frame: this one is lost */
			return -ENOSPC;
		}
		out[used++] = (uint8_t)(len >> 24);
		out[used++] = (uint8_t)(len >> 16);
		out[used++] = (uint8_t)(len >> 8);
		out[used++] = (uint8_t)len;
		memcpy(out + used, nal, len);
		used += len;
	}
	return (long)used;
}
