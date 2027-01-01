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

void fw89_surface_draw_line(struct fw89_surface *s, int x0, int y0, int x1, int y1, uint16_t color) {
	int dx = abs(x1 - x0), dy = -abs(y1 - y0);
	int stepx = x0 < x1 ? 1 : -1, stepy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	for (;;) {
		if (x0 >= 0 && y0 >= 0 && x0 < s->width && y0 < s->height)
			s->pixels[(size_t)y0 * (size_t)s->stride + x0] = color;
		if (x0 == x1 && y0 == y1)
			return;
		int e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x0 += stepx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += stepy;
		}
	}
}
