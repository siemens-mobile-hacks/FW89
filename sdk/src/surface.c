/* SPDX-License-Identifier: MIT */
/* Drawing surfaces (fw89/canvas.h): clipped fills, copies and lines on RGB565 pixels. */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/canvas.h>

struct fw89_surface *fw89_surface_create(int w, int h) {
	if (w <= 0 || h <= 0 || (size_t)w > SIZE_MAX / sizeof(uint16_t) / (size_t)h)
		return NULL;
	struct fw89_surface *s = malloc(sizeof(*s));
	if (!s)
		return NULL;
	s->pixels = calloc((size_t)w * (size_t)h, sizeof(uint16_t));
	if (!s->pixels) {
		free(s);
		return NULL;
	}
	s->width = w;
	s->height = h;
	s->stride = w;
	return s;
}

void fw89_surface_destroy(struct fw89_surface *s) {
	if (s) {
		free(s->pixels);
		free(s);
	}
}

/* Clips *len from *at to a surface's size, without a sum that overflows; false if nothing is left.
 * CUT gets what was cut off before it. */
static bool clip(int size, int *at, int *len, int *cut) {
	*cut = 0;
	if (*len <= 0 || *at >= size)
		return false;
	if (*at < 0) {
		*len += *at;
		if (*len <= 0)
			return false;
		*cut = -*at;
		*at = 0;
	}
	if (*len > size - *at)
		*len = size - *at;
	return true;
}

void fw89_surface_fill_rectangle(struct fw89_surface *s, int x, int y, int w, int h, uint16_t color) {
	int sx, sy;
	if (!clip(s->width, &x, &w, &sx) || !clip(s->height, &y, &h, &sy))
		return;
	for (int j = 0; j < h; j++) {
		uint16_t *p = s->pixels + (size_t)(y + j) * (size_t)s->stride + x;
		for (int i = 0; i < w; i++)
			p[i] = color;
	}
}

void fw89_surface_draw_pixels(
        struct fw89_surface *s, int x, int y, const uint16_t *src, int w, int h, int stride) {
	int sx, sy;
	if (!clip(s->width, &x, &w, &sx) || !clip(s->height, &y, &h, &sy))
		return;
	for (int j = 0; j < h; j++)
		memcpy(s->pixels + (size_t)(y + j) * (size_t)s->stride + x,
		        src + (size_t)(sy + j) * (size_t)stride + sx, (size_t)w * sizeof(uint16_t));
}

static uint32_t distance(int a, int b) {
	return a < b ? (uint32_t)b - (uint32_t)a : (uint32_t)a - (uint32_t)b;
}

/* One pixel for each step of the longer direction; the other one is rounded to the nearest. Only
 * the steps on the surface are walked, and no end is too far away. */
void fw89_surface_draw_line(struct fw89_surface *s, int x0, int y0, int x1, int y1, uint16_t color) {
	const uint32_t dx = distance(x0, x1), dy = distance(y0, y1);
	const bool steep = dy > dx;
	const int size = steep ? s->height : s->width, width = steep ? s->width : s->height;
	const int64_t from = steep ? y0 : x0, side = steep ? x0 : y0;
	const bool back = steep ? y1 < y0 : x1 < x0, side_back = steep ? x1 < x0 : y1 < y0;
	const uint32_t steps = steep ? dy : dx, rise = steep ? dx : dy, per = steps ? steps : 1;
	int64_t k = back ? from - (size - 1) : -from, last = back ? from : size - 1 - from;

	if (k < 0)
		k = 0;
	if (last > steps)
		last = steps;
	if (k > last)
		return;
	uint64_t whole = (uint64_t)k * rise / per, rest = (uint64_t)k * rise % per;
	for (; k <= last; k++) {
		const int64_t off = (int64_t)(whole + (2 * rest >= per));
		const int64_t a = back ? from - k : from + k, b = side_back ? side - off : side + off;
		if (b >= 0 && b < width)
			s->pixels[(size_t)(steep ? a : b) * (size_t)s->stride + (size_t)(steep ? b : a)] = color;
		rest += rise;
		if (rest >= per) {
			rest -= per;
			whole++;
		}
	}
}
