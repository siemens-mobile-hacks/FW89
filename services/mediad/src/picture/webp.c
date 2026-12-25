/* SPDX-License-Identifier: MIT */
/*
 * WebP through simplewebp: lossy (VP8, with an ALPH chunk) into its Y, U, V and A planes, then a
 * row at a time to RGB with the chroma upsampled between its neighbours (weights 9, 3, 3, 1, as
 * libwebp's "fancy" upsampling) and BT.601's integer coefficients, so that no RGBA copy of the
 * whole picture is made; lossless (VP8L) whole into RGBA. Not animations.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "pic.h"

#define SIMPLEWEBP_DISABLE_STDIO
#define SIMPLEWEBP_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "simplewebp.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static void in_close(void *user) {
	(void)user;
}

static size_t in_read(size_t size, void *dest, void *user) {
	return psrc_read(user, dest, size);
}

static simplewebp_bool in_seek(size_t pos, void *user) {
	return psrc_seek(user, pos);
}

static size_t in_tell(void *user) {
	return (size_t)psrc_tell(user);
}

static int clip8(int v) {
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* Y'CbCr (studio range) to RGB: 1.164 (Y - 16), 1.596 Cr, 0.391 Cb + 0.813 Cr, 2.018 Cb, in 1/256.
 */
static void yuv_rgb(int y, int u, int v, uint8_t *o) {
	int c = 298 * (y - 16) + 128;
	u -= 128;
	v -= 128;
	o[0] = (uint8_t)clip8((c + 409 * v) >> 8);
	o[1] = (uint8_t)clip8((c - 100 * u - 208 * v) >> 8);
	o[2] = (uint8_t)clip8((c + 516 * u) >> 8);
}

struct planes {
	uint8_t *y, *u, *v, *a;
	uint32_t w, h, cw, ch;
};

/* Row y as RGBA: the chroma sample nearest a pixel counts 9, its two neighbours across 3 each,
   the diagonal one 1. */
static void lossy_row(const struct planes *p, uint32_t y, uint8_t *o) {
	uint32_t cy = y / 2, fy = y & 1 ? (cy + 1 < p->ch ? cy + 1 : cy) : (cy ? cy - 1 : 0);
	const uint8_t *un = p->u + (size_t)cy * p->cw, *uf = p->u + (size_t)fy * p->cw;
	const uint8_t *vn = p->v + (size_t)cy * p->cw, *vf = p->v + (size_t)fy * p->cw;
	const uint8_t *yr = p->y + (size_t)y * p->w, *ar = p->a + (size_t)y * p->w;
	for (uint32_t x = 0; x < p->w; x++, o += 4) {
		uint32_t cx = x / 2, fx = x & 1 ? (cx + 1 < p->cw ? cx + 1 : cx) : (cx ? cx - 1 : 0);
		int u = (9 * un[cx] + 3 * un[fx] + 3 * uf[cx] + uf[fx] + 8) >> 4;
		int v = (9 * vn[cx] + 3 * vn[fx] + 3 * vf[cx] + vf[fx] + 8) >> 4;
		yuv_rgb(yr[x], u, v, o);
		o[3] = ar[x];
	}
}

/* The same with each chroma sample as it is, for a copy at most half as large: the scaler's mean
   takes the difference away, and that of the loop filter, which is left out too. */
static void lossy_row_plain(const struct planes *p, uint32_t y, uint8_t *o) {
	const uint8_t *un = p->u + (size_t)(y / 2) * p->cw, *vn = p->v + (size_t)(y / 2) * p->cw;
	const uint8_t *yr = p->y + (size_t)y * p->w, *ar = p->a + (size_t)y * p->w;
	for (uint32_t x = 0; x < p->w;) {
		int u = *un++ - 128, v = *vn++ - 128;
		int r = 409 * v, g = -100 * u - 208 * v, b = 516 * u;
		do {
			int c = 298 * (yr[x] - 16) + 128;
			o[0] = (uint8_t)clip8((c + r) >> 8);
			o[1] = (uint8_t)clip8((c + g) >> 8);
			o[2] = (uint8_t)clip8((c + b) >> 8);
			o[3] = ar[x];
			o += 4;
		} while (++x & 1 && x < p->w);
	}
}

static int lossy(struct pic_job *j, simplewebp *w, struct pic_sink *k) {
	struct planes p = {.w = j->info.w, .h = j->info.h};
	p.cw = (p.w + 1) / 2;
	p.ch = (p.h + 1) / 2;
	size_t luma = (size_t)p.w * p.h, chroma = (size_t)p.cw * p.ch;
	p.y = malloc(luma);
	p.a = malloc(luma);
	p.u = malloc(chroma);
	p.v = malloc(chroma);
	uint8_t *row = malloc((size_t)p.w * 4);
	bool plain = k->sw >= 2 * k->tw && k->sh >= 2 * k->th;
	int ret = 0;
	if (!p.y || !p.a || !p.u || !p.v || !row)
		ret = -ENOMEM;
	else if (simplewebp_decode_yuva(w, p.y, p.u, p.v, p.a, plain ? &plain : NULL) !=
	         SIMPLEWEBP_NO_ERROR)
		ret = psrc_error(j->src, -EBADMSG);
	for (uint32_t y = 0; !ret && y < p.h; y++) {
		if (plain)
			lossy_row_plain(&p, y, row);
		else
			lossy_row(&p, y, row);
		psink_row(k, row, 4);
		if (!psrc_progress(j->src, 500 + (unsigned)((uint64_t)y * 500 / p.h)))
			ret = -ECANCELED;
	}
	free(row);
	free(p.y);
	free(p.a);
	free(p.u);
	free(p.v);
	return ret;
}

static int lossless(struct pic_job *j, simplewebp *w, struct pic_sink *k) {
	uint8_t *rgba = malloc((size_t)j->info.w * j->info.h * 4);
	if (!rgba)
		return -ENOMEM;
	int ret = 0;
	if (simplewebp_decode(w, rgba, NULL) != SIMPLEWEBP_NO_ERROR)
		ret = psrc_error(j->src, -EBADMSG);
	for (uint32_t y = 0; !ret && y < j->info.h; y++)
		psink_row(k, rgba + (size_t)y * j->info.w * 4, 4);
	free(rgba);
	return ret;
}

int pic_webp(struct pic_job *j) {
	uint64_t px = (uint64_t)j->info.w * j->info.h;
	bool ll = j->info.flags & PIC_F_LOSSLESS;
	if (px > PIC_WHOLE_MAX_PIXELS)
		return -EFBIG;
	/* Lossy: the VP8 data read in, its planes (2.5 bytes a pixel) and the decoder's rows; lossless:
	   RGBA and the transforms' data. */
	if (!pic_room(ll ? px * 8 + 65536 : j->src->size + px * 3 + 262144))
		return -ENOMEM;
	simplewebp_input in = {j->src, in_close, in_read, in_seek, in_tell};
	simplewebp *w = NULL;
	psrc_seek(j->src, 0);
	j->src->by_bytes = true;
	j->src->want_ahead = true;
	simplewebp_error e = simplewebp_load(&in, NULL, &w);
	j->src->by_bytes = false;
	if (e != SIMPLEWEBP_NO_ERROR)
		return psrc_error(j->src, e == SIMPLEWEBP_ALLOC_ERROR         ? -ENOMEM
		                          : e == SIMPLEWEBP_UNSUPPORTED_ERROR ? -ENOTSUP
		                                                              : -EBADMSG);
	size_t ww, hh;
	simplewebp_get_dimensions(w, &ww, &hh);
	struct pic_sink k;
	int ret = ww != j->info.w || hh != j->info.h || (bool)simplewebp_is_lossless(w) != ll
	                  ? -EBADMSG
	                  : psink_init(&k, j->info.w, j->info.h, j->crop, j->tw, j->th, j->o->bg,
	                            j->p->px);
	if (!ret) {
		ret = ll ? lossless(j, w, &k) : lossy(j, w, &k);
		psink_free(&k);
	}
	simplewebp_unload(w);
	return ret;
}
