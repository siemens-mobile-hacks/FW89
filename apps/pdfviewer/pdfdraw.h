/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum samples {
	GLYPH,
	GRAY,
	RGB,
	RGB565,
	STENCIL
};
struct bitmap {
	int w, h;
	uint16_t px[];
};
struct matrix {
	float a, b, c, d, x, y;
};
struct point {
	int x, y;
	bool start;
};
struct graphics {
	struct matrix ctm, line, pen;
	float size, leading, spacing, word, scale, rise;
	int mode;
	uint16_t fill, stroke;
};
struct drawing {
	struct bitmap *page;
	struct graphics g, stack[24];
	unsigned depth, overflow, count, budget;
	struct point path[512];
};

struct matrix compose(struct matrix a, struct matrix b);
void draw_glyph(struct drawing *d, unsigned c);
void draw_image(struct drawing *d, const void *data, int w, int h, enum samples format, int bits,
        bool invert);
void draw_op(struct drawing *d, const char *op, const float *v, int n);
