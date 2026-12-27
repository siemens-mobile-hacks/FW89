/* SPDX-License-Identifier: MIT */
/*
 * enc_m4v over PacketVideo's MPEG-4 Part 2 encoder (third_party/codecs/pvm4venc, the one the
 * stock firmware records with, doc/hw/camera-stock.md): Simple Profile without resync markers,
 * a constant quantiser chosen per VOP, half-pel motion search, AC prediction, no frame skipping.
 * PacketVideo allocates its state once, in PVInitVideoEncoder; its malloc and free are
 * redirected here (third_party/codecs/CMakeLists.txt) and served from the caller's work memory.
 */
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <encode/encode.h>

#include "mp4def.h"
#include "mp4enc_api.h"
#include "mp4lib_int.h"

/* Simple Profile @ Level 3 allows 11880 macroblocks a second; PacketVideo codes a picture only
   when its frame-rate grid has moved on, so the grid is made as fine as the level allows. */
#define LEVEL_MBS 11880
#define MAX_RATE  120
/* CIF: a grid of 30 steps a second at least, so pictures up to 30 a second keep their times. */
#define MAX_MBS   (LEVEL_MBS / 30)

struct state {
	VideoEncControls ctrl;
	unsigned w, h, gap_ms;
	uint8_t *frame; /* the picture being coded, planar 4:2:0; the reference for enc_m4v_reference */
	uint8_t *heap, *heap_end;
	uint8_t *fast, *fast_end;
	uint32_t last_ms;
	bool started, force_key;
};

static size_t align8(size_t n) {
	return (n + 7) & ~(size_t)7;
}

static struct state *get(void *work) {
	return (struct state *)(((uintptr_t)work + 7) & ~(uintptr_t)7);
}

/* PacketVideo's heap: only open while enc_m4v_init runs, so an encoder never allocates later
   (its overrun buffer cannot grow: an over-long VOP fails instead, see enc_m4v_vop). */
static struct state *heap_owner;

void *enc_m4v_pv_malloc(size_t n);
void *enc_m4v_pv_calloc(size_t count, size_t n);
void enc_m4v_pv_free(void *p);

void *enc_m4v_pv_malloc(size_t n) {
	struct state *s = heap_owner;
	/* What every macroblock works in: its samples, prediction, coefficients and reconstruction. */
	if (s && (n == sizeof(VideoEncData) || n == sizeof(MacroBlock)) &&
	        align8(n) <= (size_t)(s->fast_end - s->fast)) {
		void *p = s->fast;
		s->fast += align8(n);
		return p;
	}
	if (!s || n > (size_t)(s->heap_end - s->heap) || align8(n) > (size_t)(s->heap_end - s->heap))
		return NULL;
	void *p = s->heap;
	s->heap += align8(n);
	return p;
}

void *enc_m4v_pv_calloc(size_t count, size_t n) {
	if (n && count > SIZE_MAX / n)
		return NULL;
	void *p = enc_m4v_pv_malloc(count * n);
	if (p)
		memset(p, 0, count * n);
	return p;
}

void enc_m4v_pv_free(void *p) {
	(void)p;
}

/* What PacketVideo's initialisation allocates (mp4enc_api.cpp, PVInitVideoEncoder): two pictures
   with 16-pel borders, about 130 bytes a macroblock and 50 KiB of fixed state (most of it the
   multi-pass rate control's samples, allocated in every mode), measured with 64-bit pointers;
   less on the phone (test_encode tries a range of sizes). */
static size_t pv_heap(unsigned w, unsigned h) {
	size_t padded = (size_t)(w + 32) * (h + 32), mbs = (size_t)(w / 16) * (h / 16);
	return 2 * align8(padded + padded / 2) + mbs * 160 + 56 * 1024;
}

size_t enc_m4v_work(unsigned width, unsigned height) {
	return 8 + align8(sizeof(struct state)) + align8((size_t)width * height * 3 / 2) +
	       pv_heap(width, height);
}

int enc_m4v_init(void *work, void *fast, size_t fast_size, unsigned width, unsigned height) {
	if (!width || !height || width % 16 || height % 16 || (width / 16) * (height / 16) > MAX_MBS)
		return -EINVAL;
	struct state *s = get(work);
	memset(s, 0, sizeof(*s));
	s->w = width;
	s->h = height;
	s->frame = (uint8_t *)s + align8(sizeof(*s));
	s->heap = s->frame + align8((size_t)width * height * 3 / 2);
	s->heap_end = s->heap + pv_heap(width, height);
	s->fast = fast;
	s->fast_end = s->fast + (fast ? fast_size : 0);
	unsigned mbs = (width / 16) * (height / 16);
	unsigned rate = LEVEL_MBS / mbs > MAX_RATE ? MAX_RATE : LEVEL_MBS / mbs;
	s->gap_ms = 1000 / rate + 1;

	VideoEncOptions o;
	PVGetDefaultEncOption(&o, 0);
	o.encMode = COMBINE_MODE_NO_ERR_RES;
	o.packetSize = 0;
	o.profile_level = SIMPLE_PROFILE_LEVEL3;
	o.rvlcEnable = PV_OFF;
	o.gobHeaderInterval = 0;
	o.numLayers = 1;
	o.timeIncRes = ENC_M4V_TIME_RESOLUTION;
	o.tickPerSrc = (int)(ENC_M4V_TIME_RESOLUTION / rate);
	o.encWidth[0] = (int)width;
	o.encHeight[0] = (int)height;
	o.encFrameRate[0] = (float)rate;
	o.bitRate[0] = 384000;
	o.iQuant[0] = o.pQuant[0] = 8;
	o.quantType[0] = 0; /* H.263 quantisation */
	o.rcType = CONSTANT_Q;
	o.vbvDelay = 1.0f;
	o.noFrameSkipped = PV_ON;
	o.intraPeriod = INT_MAX; /* I-VOPs on request (PVIFrameRequest) */
	o.numIntraMB = 0;
	o.sceneDetect = PV_OFF;
	o.searchRange = 16;
	o.mv8x8Enable = PV_OFF;
	o.intraDCVlcTh = 0;
	o.useACPred = PV_ON;
	heap_owner = s;
	Bool ok = PVInitVideoEncoder(&s->ctrl, &o);
	heap_owner = NULL;
	return ok ? 0 : -ENOMEM;
}

size_t enc_m4v_config(void *work, uint8_t *out) {
	Int n = ENC_M4V_CONFIG_MAX;
	return PVGetVolHeader(&get(work)->ctrl, out, &n, 0) ? (size_t)n : 0;
}

static void load(struct state *s, const struct enc_picture *im) {
	unsigned w = s->w, h = s->h;
	uint8_t *y = s->frame, *cb = y + w * h, *cr = cb + w * h / 4;
	for (unsigned p = 0; p < h / 2; p++)
		im->pair(im->ctx, p, y + 2 * p * w, y + (2 * p + 1) * w, cb + p * (w / 2),
		        cr + p * (w / 2));
}

long enc_m4v_vop(void *work, const struct enc_picture *im, uint32_t time_ms, bool key, unsigned qp,
        uint8_t *out, size_t cap, struct enc_m4v_stats *stats) {
	struct state *s = get(work);
	if (im->width != s->w || im->height != s->h || qp < 1 || qp > 31 || cap > INT_MAX)
		return -EINVAL;
	VideoEncData *v = (VideoEncData *)s->ctrl.videoEncoderData;
	load(s, im);
	v->encParams->InitQuantIvop[0] = v->encParams->InitQuantPvop[0] = (Int)qp;
	if (key || s->force_key)
		PVIFrameRequest(&s->ctrl);
	/* PacketVideo drops a picture that is less than one frame-rate step after the last one. */
	uint32_t ms = s->started && time_ms < s->last_ms + s->gap_ms ? s->last_ms + s->gap_ms : time_ms;
	unsigned w = s->w, h = s->h;
	VideoEncFrameIO in = {s->frame, s->frame + w * h, s->frame + w * h + w * h / 4, (Int)h, (Int)w,
	        ms};
	VideoEncFrameIO rec;
	ULong next = 0;
	Int size = (Int)cap, layer = 0;
	if (!PVEncodeVideoFrame(&s->ctrl, &in, &rec, &next, out, &size, &layer) || layer < 0)
		return -EIO;
	s->started = true;
	s->last_ms = ms;
	/* An over-long VOP went (in part) to PacketVideo's overrun buffer, which cannot grow. Its
	   reconstruction is the reference now, so the next VOP is an I-VOP. */
	if ((size_t)size > cap || v->vol[0]->stream->bitstreamBuffer != out) {
		s->force_key = true;
		return -ENOSPC;
	}
	s->force_key = false;
	struct enc_m4v_stats st = {0, 0, 0, (uint32_t)size, (uint8_t)qp,
	        v->prevBaseVop->predictionType == I_VOP};
	for (unsigned i = 0, n = (w / 16) * (h / 16); i < n; i++) {
		UChar m = v->headerInfo.Mode[i];
		if (m == MODE_SKIPPED)
			st.skipped++;
		else if (m == MODE_INTRA || m == MODE_INTRA_Q)
			st.intra++;
		else
			st.inter++;
	}
	if (stats)
		*stats = st;
	return size;
}

void enc_m4v_reference(void *work, uint8_t **y, uint8_t **cb, uint8_t **cr) {
	struct state *s = get(work);
	VideoEncData *v = (VideoEncData *)s->ctrl.videoEncoderData;
	const Vop *r = v->prevBaseVop;
	unsigned w = s->w, h = s->h, pitch = (unsigned)r->pitch;
	*y = s->frame;
	*cb = *y + w * h;
	*cr = *cb + w * h / 4;
	for (unsigned i = 0; i < h; i++)
		memcpy(*y + i * w, r->yChan + i * pitch, w);
	for (unsigned i = 0; i < h / 2; i++) {
		memcpy(*cb + i * (w / 2), r->uChan + i * (pitch / 2), w / 2);
		memcpy(*cr + i * (w / 2), r->vChan + i * (pitch / 2), w / 2);
	}
}
