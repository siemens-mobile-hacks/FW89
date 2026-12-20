/* SPDX-License-Identifier: MIT */
/* YUV to RGB565 with nearest-neighbour scaling (scale.h); BT.601 coefficients. */
#include <stdlib.h>
#include <string.h>

#include "scale.h"

#ifndef FW89_VSCALE_ARM
#define FW89_VSCALE_ARM 0
#endif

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

/* Copy the high green bit to the new low bit, ignoring the block flag in bit 15. */
static inline uint16_t rgb555(uint16_t c) {
	return (uint16_t)(((c & 0x7fe0) << 1) | ((c >> 4) & 32) | (c & 31));
}

static inline uint32_t rgb555_pair(uint32_t c) {
	return ((c & 0x7fe07fe0) << 1) | ((c >> 4) & 0x00200020) | (c & 0x001f001f);
}

/* Two rows at a time, a cache line across. A fixed count for complete
   strips lets the compiler schedule the strided loads ahead of the shifts. */
static inline void turn_rgb555(const uint16_t *src, int pitch, uint16_t *dst,
        int stride, int width, int count) {
	for (int y = 0; y < width; y += 2) {
		pair *out = (pair *)(dst + y * stride);
		const pair *in = (const pair *)(src + width - y - 2);
		for (int i = 0; i < count; i++) {
			uint32_t a = in[i * pitch], b = in[i * pitch + pitch / 2];
			out[i] = rgb555_pair((a >> 16) | (b & 0xffff0000));
			out[i + stride / 2] = rgb555_pair((a & 65535) | (b << 16));
		}
	}
}

void vscale_blocks(const struct vscale_src *s, uint16_t *dst, int stride, int turns,
        const struct vscale_blocks *now, const struct vscale_blocks *prev) {
	const uint16_t *src = (const uint16_t *)s->y;
	for (int y = 0; y < s->h; y += 4) {
		for (int col = 0; col * 128 < s->w; col++) {
			uint32_t dirty = now->row[y / 4][col] | prev->row[y / 4][col];
			while (dirty) {
				/* Remove a contiguous run, including one ending at bit 31. */
				int bit = __builtin_ctz(dirty);
				int x = col * 128 + bit * 4;
				uint32_t run = dirty >> bit;
				int n = run == UINT32_MAX ? 32 : __builtin_ctz(~run);
				int w = n * 4;
				dirty &= dirty + (1u << bit);
				const uint16_t *p = src + y * s->y_stride + x;
				if (turns) {
					turn_rgb555(p, s->y_stride, dst + y + (s->w - x - w) * stride, stride, w, 2);
				} else {
					for (int i = 0; i < 4; i++) {
						const pair *in = (const pair *)(p + i * s->y_stride);
						pair *out = (pair *)(dst + (y + i) * stride + x);
						for (int j = 0; j < w / 2; j++)
							out[j] = rgb555_pair(in[j]);
					}
				}
			}
		}
	}
}

#if FW89_VSCALE_ARM
void vscale_rgb555_armv5te(uint16_t *dst, const uint16_t *src, int width);
#endif

void vscale_rgb555(const struct vscale_map *m, const struct vscale_src *s, uint16_t *dst, int stride) {
	const uint16_t *src = (const uint16_t *)s->y;
	bool pairs = !(((uintptr_t)dst | (uintptr_t)src) & 3) &&
	             !((m->dw | m->dh | stride | s->y_stride) & 1);
	if (pairs && !m->turns && m->dw == s->w && m->dh == s->h) {
#if FW89_VSCALE_ARM
		if (m->dw > 0 && m->dw % 24 == 0) {
			for (int y = 0; y < m->dh; y++)
				vscale_rgb555_armv5te(dst + y * stride, src + y * s->y_stride, m->dw);
			return;
		}
#endif
		for (int y = 0; y < m->dh; y++) {
			const pair *in = (const pair *)(src + y * s->y_stride);
			pair *out = (pair *)(dst + y * stride);
			/* One 32-byte cache line. Load ahead of the shifts to keep
			   the ARM926 busy while the next words arrive. */
			int x = 0;
			for (; x + 8 <= m->dw / 2; x += 8) {
				uint32_t a = in[x], b = in[x + 1], c = in[x + 2], d = in[x + 3];
				uint32_t e = in[x + 4], f = in[x + 5], g = in[x + 6], h = in[x + 7];
				out[x] = rgb555_pair(a);
				out[x + 1] = rgb555_pair(b);
				out[x + 2] = rgb555_pair(c);
				out[x + 3] = rgb555_pair(d);
				out[x + 4] = rgb555_pair(e);
				out[x + 5] = rgb555_pair(f);
				out[x + 6] = rgb555_pair(g);
				out[x + 7] = rgb555_pair(h);
			}
			for (; x < m->dw / 2; x++)
				out[x] = rgb555_pair(in[x]);
		}
		return;
	}
	/* A scaled upright picture reads consecutive rows. Gather two mapped
	   pixels before expanding green, even for odd heights and padded input. */
	if (!m->turns && !((uintptr_t)dst & 3) && !((m->dw | stride) & 1)) {
		bool enlarge = 2 * m->dw == 3 * s->w;
		bool reduce = 4 * m->dw == 3 * s->w;
		for (int y = 0; y < m->dh; y++) {
			const uint16_t *in = src + m->row_y[y];
			pair *out = (pair *)(dst + y * stride);
			if (y && m->row_y[y] == m->row_y[y - 1]) {
				memcpy(out, out - stride / 2, (size_t)m->dw * sizeof(*dst));
				continue;
			}
			/* EL71 upright. At 3:2 the map selects 0,1,1,2,3,3. At
			   3:4 it selects 0,2,3,4,6,7. Both write three pairs. */
			if (enlarge && !((uintptr_t)in & 3)) {
				const pair *p = (const pair *)in;
				for (int x = 0; x < m->dw; x += 6, p += 2, out += 3) {
					uint32_t a = rgb555_pair(p[0]), b = rgb555_pair(p[1]);
					out[0] = a;
					out[1] = (a >> 16) | (b << 16);
					out[2] = (b >> 16) | (b & 0xffff0000);
				}
				continue;
			}
			if (reduce && !((uintptr_t)in & 3)) {
				const pair *p = (const pair *)in;
				for (int x = 0; x < m->dw; x += 6, p += 4, out += 3) {
					out[0] = rgb555_pair((p[0] & 65535) | (p[1] << 16));
					out[1] = rgb555_pair((p[1] >> 16) | (p[2] << 16));
					out[2] = rgb555_pair(p[3]);
				}
				continue;
			}
			for (int x = 0; x < m->dw; x += 2) {
				uint32_t a = in[m->along_y[x]], b = in[m->along_y[x + 1]];
				out[x / 2] = rgb555_pair(a | b << 16);
			}
		}
		return;
	}
	if (pairs && m->turns && m->dw == s->h && m->dh == s->w) {
		int x = 0;
		for (; x + 16 <= m->dw; x += 16)
			turn_rgb555(src + x * s->y_stride, s->y_stride, dst + x, stride, s->w, 8);
		if (x < m->dw)
			turn_rgb555(src + x * s->y_stride, s->y_stride, dst + x, stride, s->w,
			        (m->dw - x) / 2);
		return;
	}
	for (int x = 0; x < m->dw; x += 16) {
		int end = x + 16 < m->dw ? x + 16 : m->dw;
		for (int y = 0; y < m->dh; y++) {
			const uint16_t *row = src + m->row_y[y];
			uint16_t *out = dst + y * stride;
			for (int i = x; i < end; i++)
				out[i] = rgb555(row[m->along_y[i]]);
		}
	}
}

/* A quarter turn at native size on the EL71. A whole destination scanline touches
 * 240 luma and 2 x 120 chroma lines before revisiting any of them on the next
 * scanline. Work in strips one RGB565 cache line wide instead. Two adjacent
 * destination rows let us use each 4:2:0 chroma sample for all four pixels. */
static bool turn_420(const struct vscale_map *m) {
	return m->turns && m->dw == m->sh && m->dh == m->sw && !((m->dw | m->dh) & 1) &&
	       m->cx == 1 && m->cy == 1;
}

static inline uint32_t rgb565(int l, const uint16_t *r, const uint16_t *g, const uint16_t *b) {
	return r[l] | g[l] | b[l];
}

static inline void turn_columns(const struct vscale_src *restrict s, void *restrict dst,
        int stride, bool vuy, int x0, int count) {
	const struct ctab *c = &tabs[s->full_range ? 1 : 0];
	for (int y = 0; y < s->w; y += 2) {
		int col = s->w - 2 - y;
		size_t row = (size_t)y * stride + x0;
		const uint8_t *py = s->y + x0 * s->y_stride + col;
		int base = x0 / 2 * s->c_stride + col / 2;
		for (int i = 0; i < count; i++) {
			int x = 2 * i;
			const uint8_t *a = py + x * s->y_stride;
			const uint8_t *b = a + s->y_stride;
			int ci = base + i * s->c_stride;
			unsigned u = s->u[ci], v = s->v[ci];
			/* The right column becomes the top row after the turn. */
			if (vuy) {
				uint32_t uv = u << 8 | v;
				uint32_t *o = (uint32_t *)dst + row + x;
				o[0] = a[1] << 16 | uv;
				o[1] = b[1] << 16 | uv;
				o[stride] = a[0] << 16 | uv;
				o[stride + 1] = b[0] << 16 | uv;
			} else {
				const uint16_t *red = clamp_r + CLAMP_OFF + c->vr[v];
				const uint16_t *green = clamp_g + CLAMP_OFF - c->ug[u] - c->vg[v];
				const uint16_t *blue = clamp_b + CLAMP_OFF + c->ub[u];
				uint16_t *o = (uint16_t *)dst + row + x;
				*(pair *)(void *)o = rgb565(c->y[a[1]], red, green, blue) |
				                       rgb565(c->y[b[1]], red, green, blue) << 16;
				*(pair *)(void *)(o + stride) = rgb565(c->y[a[0]], red, green, blue) |
				                                rgb565(c->y[b[0]], red, green, blue) << 16;
			}
		}
	}
}

#if FW89_VSCALE_ARM
void vscale_turn_420_armv5te(uint32_t *dst, int stride, const uint8_t *y, const uint8_t *u,
        const uint8_t *v, int ys, int cs, int pairs);
#endif

static inline void turn_strip(
        const struct vscale_src *restrict s, void *restrict dst, int stride, bool vuy) {
	int x = 0;
#if FW89_VSCALE_ARM
	if (vuy) {
		for (; x + 16 <= s->h; x += 16) {
			int c = x / 2 * s->c_stride + s->w / 2 - 1;
			vscale_turn_420_armv5te((uint32_t *)dst + x, stride,
			        s->y + x * s->y_stride + s->w - 2, s->u + c, s->v + c,
			        s->y_stride, s->c_stride, s->w / 2);
		}
	}
#endif
	for (; x + 16 <= s->h; x += 16)
		turn_columns(s, dst, stride, vuy, x, 8);
	if (x < s->h)
		turn_columns(s, dst, stride, vuy, x, (s->h - x) / 2);
}

/* At exactly 2x the centred nearest-neighbour map repeats each pixel twice
 * on two consecutive rows. Pack or convert it once, then fill that square. */
static bool double_size(const struct vscale_map *m) {
	return m->dw == 2 * (m->turns ? m->sh : m->sw) &&
	       m->dh == 2 * (m->turns ? m->sw : m->sh);
}

static inline void double_pixels(const struct vscale_map *m, const struct vscale_src *s,
        void *restrict dst, int stride, bool vuy) {
	const struct ctab *c = &tabs[m->full_range ? 1 : 0];
	for (int y = 0; y < m->dh; y += 2) {
		const uint8_t *py = s->y + m->row_y[y];
		const uint8_t *pu = s->u + m->row_c[y], *pv = s->v + m->row_c[y];
		size_t row = (size_t)y * stride;
		for (int x = 0; x < m->dw; x += 2) {
			int ci = m->along_c[x];
			unsigned l = py[m->along_y[x]], u = pu[ci], v = pv[ci];
			if (vuy) {
				uint32_t word = l << 16 | u << 8 | v;
				uint32_t *o = (uint32_t *)dst + row + x;
				o[0] = o[1] = o[stride] = o[stride + 1] = word;
			} else {
				int ly = c->y[l] + CLAMP_OFF;
				uint32_t pixel = clamp_r[ly + c->vr[v]] |
				                 clamp_g[ly - c->ug[u] - c->vg[v]] |
				                 clamp_b[ly + c->ub[u]];
				uint16_t *o = (uint16_t *)dst + row + x;
				uint32_t both = pixel | (pixel << 16);
				*(pair *)(void *)o = both;
				*(pair *)(void *)(o + stride) = both;
			}
		}
	}
}

/* At 3:2 (160 to 240) centred sampling picks 0,1,1 then 2,3,3.
 * Each 3 x 3 output square uses one 4:2:0 chroma pair and four lumas. */
static bool three_halves(const struct vscale_map *m) {
	return !m->turns && m->cx == 1 && m->cy == 1 && 2 * m->dw == 3 * m->sw &&
	       2 * m->dh == 3 * m->sh;
}

static bool native_420(const struct vscale_map *m) {
	return !m->turns && m->cx == 1 && m->cy == 1 && m->dw == m->sw &&
	       m->dh == m->sh && !((m->sw | m->sh) & 1);
}

#if FW89_VSCALE_ARM
void vscale_vuy_420_armv5te(uint32_t *dst, int stride, const uint8_t *a, const uint8_t *b,
        const uint8_t *u, const uint8_t *v, int pairs, int step);
#endif

/* One chroma pair per 2 x 2 source square. At native size write its
 * four pixels directly. For 3:2 repeat the right column and bottom row. */
static inline void square_420(const struct vscale_src *restrict s,
        void *restrict dst, int stride, bool vuy, int step) {
	const struct ctab *c = &tabs[s->full_range ? 1 : 0];
	for (int y = 0; y < s->h / 2; y++) {
		const uint8_t *a = s->y + 2 * y * s->y_stride;
		const uint8_t *b = a + s->y_stride;
		const uint8_t *pu = s->u + y * s->c_stride;
		const uint8_t *pv = s->v + y * s->c_stride;
#if FW89_VSCALE_ARM
		if (vuy && s->w >= 2) {
			vscale_vuy_420_armv5te((uint32_t *)dst + (size_t)y * stride * step,
			        stride, a, b, pu, pv, s->w / 2, step);
			continue;
		}
#endif
		for (int i = 0; i < s->w / 2; i++) {
			size_t j = step * ((size_t)y * stride + i);
			unsigned u = pu[i], v = pv[i];
			if (vuy) {
				uint32_t uv = u << 8 | v;
				uint32_t *o = (uint32_t *)dst + j;
				o[0] = a[2 * i] << 16 | uv;
				o[1] = a[2 * i + 1] << 16 | uv;
				o[stride] = b[2 * i] << 16 | uv;
				o[stride + 1] = b[2 * i + 1] << 16 | uv;
				if (step == 3) {
					o[2] = o[1];
					o[2 * stride] = o[stride];
					o[stride + 2] = o[2 * stride + 1] = o[2 * stride + 2] = o[stride + 1];
				}
			} else {
				const uint16_t *red = clamp_r + CLAMP_OFF + c->vr[v];
				const uint16_t *green = clamp_g + CLAMP_OFF - c->ug[u] - c->vg[v];
				const uint16_t *blue = clamp_b + CLAMP_OFF + c->ub[u];
				uint16_t *o = (uint16_t *)dst + j;
				o[0] = rgb565(c->y[a[2 * i]], red, green, blue);
				o[1] = rgb565(c->y[a[2 * i + 1]], red, green, blue);
				o[stride] = rgb565(c->y[b[2 * i]], red, green, blue);
				o[stride + 1] = rgb565(c->y[b[2 * i + 1]], red, green, blue);
				if (step == 3) {
					o[2] = o[1];
					o[2 * stride] = o[stride];
					o[stride + 2] = o[2 * stride + 1] = o[2 * stride + 2] = o[stride + 1];
				}
			}
		}
	}
}

#if FW89_VSCALE_ARM
/* scale_armv5te.S */
void vscale_vuy_43_armv5te(
        uint32_t *o, const uint8_t *py, const uint8_t *pu, const uint8_t *pv, int groups);
#endif

static bool reduce_four_to_three(const struct vscale_map *m) {
	return !m->turns && m->cx == 1 && m->sw * 3 == m->dw * 4;
}

/* Each source pixel occurs once or twice and the last pair is complete. */
static bool expand_pairs(const struct vscale_map *m) {
	return !m->turns && m->cx == 1 && !(m->sw & 1) && m->sw < m->dw && m->dw < 2 * m->sw;
}

void vscale_run(const struct vscale_map *m, const struct vscale_src *s, uint16_t *dst, int stride) {
	if (three_halves(m)) {
		square_420(s, dst, stride, false, 3);
		return;
	}
	if (native_420(m)) {
		square_420(s, dst, stride, false, 2);
		return;
	}
	if (!(stride & 1) && !((uintptr_t)dst & 3)) {
		if (turn_420(m)) {
			turn_strip(s, dst, stride, false);
			return;
		}
		if (double_size(m)) {
			double_pixels(m, s, dst, stride, false);
			return;
		}
	}
	const struct ctab *c = &tabs[m->full_range ? 1 : 0];
	const uint16_t *cr = clamp_r + CLAMP_OFF, *cg = clamp_g + CLAMP_OFF, *cb = clamp_b + CLAMP_OFF;

	for (int y = 0; y < m->dh; y++) {
		const uint8_t *py = s->y + m->row_y[y];
		const uint8_t *pu = s->u + m->row_c[y], *pv = s->v + m->row_c[y];
		const int32_t *ay = m->along_y, *ac = m->along_c;
		uint16_t *o = dst + (size_t)y * stride;
		if (y && m->row_y[y] == m->row_y[y - 1] && m->row_c[y] == m->row_c[y - 1]) {
			memcpy(o, o - stride, (size_t)m->dw * sizeof(*o));
			continue;
		}
		/* A 4:3 reduction picks lumas 0, 2 and 3 of each four. Reuse the
		   chroma terms across the last two pixels and, when possible,
		   across two rows. The row map also covers 4:2:2 and padding. */
		if (reduce_four_to_three(m)) {
			bool both = y + 1 < m->dh && m->row_c[y] == m->row_c[y + 1];
			const uint8_t *bottom = both ? s->y + m->row_y[y + 1] : NULL;
			for (int i = 0; i < m->sw; i += 4) {
				unsigned u = pu[i / 2], v = pv[i / 2];
				const uint16_t *r = cr + c->vr[v];
				const uint16_t *g = cg - c->ug[u] - c->vg[v];
				const uint16_t *b = cb + c->ub[u];
				o[0] = rgb565(c->y[py[i]], r, g, b);
				if (both)
					o[stride] = rgb565(c->y[bottom[i]], r, g, b);
				u = pu[i / 2 + 1];
				v = pv[i / 2 + 1];
				r = cr + c->vr[v];
				g = cg - c->ug[u] - c->vg[v];
				b = cb + c->ub[u];
				o[1] = rgb565(c->y[py[i + 2]], r, g, b);
				o[2] = rgb565(c->y[py[i + 3]], r, g, b);
				if (both) {
					o[stride + 1] = rgb565(c->y[bottom[i + 2]], r, g, b);
					o[stride + 2] = rgb565(c->y[bottom[i + 3]], r, g, b);
				}
				o += 3;
			}
			y += both;
			continue;
		}
		if (expand_pairs(m)) {
			/* Convert both lumas sharing each chroma pair only once. */
			int x = 0;
			for (int i = 0; i < m->sw; i += 2) {
				unsigned u = pu[i / 2], v = pv[i / 2];
				const uint16_t *r = cr + c->vr[v];
				const uint16_t *g = cg - c->ug[u] - c->vg[v];
				const uint16_t *b = cb + c->ub[u];
				uint16_t first = rgb565(c->y[py[i]], r, g, b);
				uint16_t second = rgb565(c->y[py[i + 1]], r, g, b);
				o[x++] = first;
				if (ay[x] == i)
					o[x++] = first;
				o[x++] = second;
				if (x < m->dw && ay[x] == i + 1)
					o[x++] = second;
			}
			continue;
		}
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
	if (three_halves(m)) {
		square_420(s, dst, stride, true, 3);
		return;
	}
	if (native_420(m)) {
		square_420(s, dst, stride, true, 2);
		return;
	}
	if (turn_420(m)) {
		turn_strip(s, dst, stride, true);
		return;
	}
	if (double_size(m)) {
		double_pixels(m, s, dst, stride, true);
		return;
	}
	for (int y = 0; y < m->dh; y++) {
		const uint8_t *py = s->y + m->row_y[y];
		const uint8_t *pu = s->u + m->row_c[y], *pv = s->v + m->row_c[y];
		const int32_t *ay = m->along_y, *ac = m->along_c;
		uint32_t *o = dst + (size_t)y * stride;
		if (y && m->row_y[y] == m->row_y[y - 1] && m->row_c[y] == m->row_c[y - 1]) {
			memcpy(o, o - stride, (size_t)m->dw * sizeof(*o));
			continue;
		}

		/* Native-width 4:2:0 and 4:2:2 share chroma across each pair. */
		int x = 0;
		if (reduce_four_to_three(m)) {
			/* 320 -> 240 (and any 4:3 reduction). Centred sampling picks luma
			   0, 2, 3 and chroma 0, 1, 1 from every four source pixels. */
			int i = 0;
#if FW89_VSCALE_ARM
			if (!(((uintptr_t)py | (uintptr_t)pu | (uintptr_t)pv) & 3)) {
				int n = m->dw / 6;
				vscale_vuy_43_armv5te(o, py, pu, pv, n);
				x = 6 * n;
				i = 8 * n;
			}
#endif
			for (; x < m->dw; x += 3, i += 4) {
				uint32_t uv0 = (uint32_t)pu[i / 2] << 8 | pv[i / 2];
				uint32_t uv1 = (uint32_t)pu[i / 2 + 1] << 8 | pv[i / 2 + 1];
				o[x] = (uint32_t)py[i] << 16 | uv0;
				o[x + 1] = (uint32_t)py[i + 2] << 16 | uv1;
				o[x + 2] = (uint32_t)py[i + 3] << 16 | uv1;
			}
		} else if (expand_pairs(m)) {
			/* Each source pixel occurs once or twice. Read one chroma
			 * pair and both lumas, then repeat where the map says to. */
			for (int i = 0; i < m->sw; i += 2) {
				uint32_t uv = (uint32_t)pu[i / 2] << 8 | pv[i / 2];
				uint32_t w0 = (uint32_t)py[i] << 16 | uv;
				uint32_t w1 = (uint32_t)py[i + 1] << 16 | uv;
				o[x++] = w0;
				if (ay[x] == i)
					o[x++] = w0;
				o[x++] = w1;
				if (x < m->dw && ay[x] == i + 1)
					o[x++] = w1;
			}
		} else if (!m->turns && m->dw == m->sw && m->cx == 1) {
			for (; x + 1 < m->dw; x += 2) {
				uint32_t uv = (uint32_t)pu[x / 2] << 8 | pv[x / 2];
				o[x] = (uint32_t)py[x] << 16 | uv;
				o[x + 1] = (uint32_t)py[x + 1] << 16 | uv;
			}
		}
		for (; x < m->dw; x++) {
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
