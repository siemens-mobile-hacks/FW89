/* SPDX-License-Identifier: MIT */
/* YUV to RGB565 with nearest-neighbour scaling (scale.h); BT.601 coefficients. */
#include <stdlib.h>
#include <string.h>

#include "scale.h"

#define CLAMP_OFF 384

/* Two RGB565 pixels stored at once (little-endian: the first in the low half). */
typedef uint32_t __attribute__((may_alias)) pair;

struct ctab {
	int16_t y[256], vr[256], ug[256], vg[256], ub[256];
};

static struct ctab tabs[2]; /* video levels, full range */
static uint16_t clamp_r[1024], clamp_g[1024], clamp_b[1024];
static bool tabs_ready;

static void make_tabs(void) {
	for (int i = 0; i < 1024; i++) {
		int v = i - CLAMP_OFF;
		v = v < 0 ? 0 : v > 255 ? 255 : v;
		clamp_r[i] = (uint16_t)((v >> 3) << 11);
		clamp_g[i] = (uint16_t)((v >> 2) << 5);
		clamp_b[i] = (uint16_t)(v >> 3);
	}
	for (int i = 0; i < 256; i++) {
		int c = i - 128;
		/* 16.16 fixed point: 1.164, 1.596, 0.391, 0.813, 2.018 (video levels) */
		tabs[0].y[i] = (int16_t)(((i - 16) * 76309 + 32768) >> 16);
		tabs[0].vr[i] = (int16_t)((c * 104597 + 32768) >> 16);
		tabs[0].ug[i] = (int16_t)((c * 25675 + 32768) >> 16);
		tabs[0].vg[i] = (int16_t)((c * 53279 + 32768) >> 16);
		tabs[0].ub[i] = (int16_t)((c * 132201 + 32768) >> 16);
		/* 1.402, 0.344, 0.714, 1.772 (full range) */
		tabs[1].y[i] = (int16_t)i;
		tabs[1].vr[i] = (int16_t)((c * 91881 + 32768) >> 16);
		tabs[1].ug[i] = (int16_t)((c * 22554 + 32768) >> 16);
		tabs[1].vg[i] = (int16_t)((c * 46802 + 32768) >> 16);
		tabs[1].ub[i] = (int16_t)((c * 116130 + 32768) >> 16);
	}
	tabs_ready = true;
}

void vscale_fit(
        int sw, int sh, int sar_num, int sar_den, int box_w, int box_h, int turns, int *w, int *h) {
	int64_t dw = sw, dh = sh; /* display size of the source */

	if (sar_num > 0 && sar_den > 0)
		dw = (int64_t)sw * sar_num / sar_den;
	if (turns & 1) {
		int64_t t = dw;
		dw = dh;
		dh = t;
	}
	if (dw <= 0 || dh <= 0 || box_w <= 0 || box_h <= 0) {
		*w = *h = 0;
		return;
	}
	if (dw * box_h > dh * box_w) {
		*w = box_w;
		*h = (int)((dh * box_w + dw / 2) / dw);
	} else {
		*h = box_h;
		*w = (int)((dw * box_h + dh / 2) / dh);
	}
	if (*w < 1)
		*w = 1;
	if (*h < 1)
		*h = 1;
}

void vscale_free(struct vscale_map *m) {
	free(m->along_y);
	memset(m, 0, sizeof(*m));
}

bool vscale_matches(const struct vscale_map *m, const struct vscale_src *s) {
	return m->along_y && m->sw == s->w && m->sh == s->h && m->cx == s->cx && m->cy == s->cy &&
	       m->y_stride == s->y_stride && m->c_stride == s->c_stride &&
	       m->full_range == s->full_range;
}

/* Source index of destination i of n over a source of len, centred. */
static int pick(int i, int n, int len) {
	int v = (int)(((int64_t)(2 * i + 1) * len) / (2 * n));
	return v >= len ? len - 1 : v;
}

bool vscale_map(struct vscale_map *m, const struct vscale_src *s, int dw, int dh, int turns) {
	if (!tabs_ready)
		make_tabs();
	vscale_free(m);
	int32_t *t = malloc(sizeof(int32_t) * 2 * ((size_t)dw + (size_t)dh));
	if (!t)
		return false;
	m->along_y = t;
	m->along_c = t + dw;
	m->row_y = t + 2 * dw;
	m->row_c = t + 2 * dw + dh;
	m->sw = s->w;
	m->sh = s->h;
	m->cx = s->cx;
	m->cy = s->cy;
	m->y_stride = s->y_stride;
	m->c_stride = s->c_stride;
	m->dw = dw;
	m->dh = dh;
	m->turns = turns & 1;
	m->full_range = s->full_range;
	if (!m->turns) {
		for (int x = 0; x < dw; x++) {
			int sx = pick(x, dw, s->w);
			m->along_y[x] = sx;
			m->along_c[x] = sx >> s->cx;
		}
		for (int y = 0; y < dh; y++) {
			int sy = pick(y, dh, s->h);
			m->row_y[y] = sy * s->y_stride;
			m->row_c[y] = (sy >> s->cy) * s->c_stride;
		}
	} else {
		/* Counter-clockwise, as the stock player (doc/hw/stock-video-rotation.md): the
		   picture's top at the screen's left, its right at the screen's top. */
		for (int x = 0; x < dw; x++) {
			int sy = pick(x, dw, s->h);
			m->along_y[x] = sy * s->y_stride;
			m->along_c[x] = (sy >> s->cy) * s->c_stride;
		}
		for (int y = 0; y < dh; y++) {
			int sx = s->w - 1 - pick(y, dh, s->w);
			m->row_y[y] = sx;
			m->row_c[y] = sx >> s->cx;
		}
	}
	return true;
}

void vscale_run(const struct vscale_map *m, const struct vscale_src *s, uint16_t *dst, int stride) {
	const struct ctab *c = &tabs[m->full_range ? 1 : 0];
	const uint16_t *cr = clamp_r + CLAMP_OFF, *cg = clamp_g + CLAMP_OFF, *cb = clamp_b + CLAMP_OFF;

	for (int y = 0; y < m->dh; y++) {
		const uint8_t *py = s->y + m->row_y[y];
		const uint8_t *pu = s->u + m->row_c[y], *pv = s->v + m->row_c[y];
		const int32_t *ay = m->along_y, *ac = m->along_c;
		uint16_t *o = dst + (size_t)y * stride;
		int x = 0, n = m->dw;

		if (((uintptr_t)o & 2) && n > 0) {
			int l = c->y[py[ay[0]]];
			unsigned u = pu[ac[0]], v = pv[ac[0]];
			o[0] = (uint16_t)(cr[l + c->vr[v]] | cg[l - c->ug[u] - c->vg[v]] | cb[l + c->ub[u]]);
			x = 1;
		}
		/* Two pixels a step, one 32-bit store; the chroma terms once when they share a sample
		   (most of a downscale). */
		for (; x + 1 < n; x += 2) {
			int c0 = ac[x], c1 = ac[x + 1];
			unsigned u = pu[c0], v = pv[c0];
			int rv = c->vr[v], gc = c->ug[u] + c->vg[v], bu = c->ub[u];
			int l0 = c->y[py[ay[x]]], l1 = c->y[py[ay[x + 1]]];
			uint32_t p0 = cr[l0 + rv] | cg[l0 - gc] | cb[l0 + bu];
			if (c1 != c0) {
				u = pu[c1];
				v = pv[c1];
				rv = c->vr[v];
				gc = c->ug[u] + c->vg[v];
				bu = c->ub[u];
			}
			uint32_t p1 = cr[l1 + rv] | cg[l1 - gc] | cb[l1 + bu];
			*(pair *)(void *)&o[x] = p0 | p1 << 16;
		}
		if (x < n) {
			int l = c->y[py[ay[x]]];
			unsigned u = pu[ac[x]], v = pv[ac[x]];
			o[x] = (uint16_t)(cr[l + c->vr[v]] | cg[l - c->ug[u] - c->vg[v]] | cb[l + c->ub[u]]);
		}
	}
}

void vscale_run_vuy(
        const struct vscale_map *m, const struct vscale_src *s, uint32_t *dst, int stride) {
	for (int y = 0; y < m->dh; y++) {
		const uint8_t *py = s->y + m->row_y[y];
		const uint8_t *pu = s->u + m->row_c[y], *pv = s->v + m->row_c[y];
		const int32_t *ay = m->along_y, *ac = m->along_c;
		uint32_t *o = dst + (size_t)y * stride;

		for (int x = 0; x < m->dw; x++) {
			int c = ac[x];
			o[x] = (uint32_t)py[ay[x]] << 16 | (uint32_t)pu[c] << 8 | pv[c];
		}
	}
}

void vscale_vuy_to_rgb565(const uint32_t *src, int n, uint16_t *dst) {
	if (!tabs_ready)
		make_tabs();
	const struct ctab *c = &tabs[0];
	const uint16_t *cr = clamp_r + CLAMP_OFF, *cg = clamp_g + CLAMP_OFF, *cb = clamp_b + CLAMP_OFF;

	for (int i = 0; i < n; i++) {
		uint32_t w = src[i];
		int l = c->y[w >> 16 & 0xFF];
		unsigned u = w >> 8 & 0xFF, v = w & 0xFF;
		dst[i] = (uint16_t)(cr[l + c->vr[v]] | cg[l - c->ug[u] - c->vg[v]] | cb[l + c->ub[u]]);
	}
}
