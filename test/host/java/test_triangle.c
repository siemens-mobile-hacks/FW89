/* SPDX-License-Identifier: MIT */
/* The original double-precision edge test from fw89.midp.Native, at pixel centres. */
#include "gfx.h"
#include <math.h>
#include <stdio.h>

enum { WIDTH = 37, HEIGHT = 29 };

static int check(const int x[3], const int y[3]) {
	struct gfx_clip c = {2, 1, WIDTH - 3, HEIGHT - 1};
	int32_t pixels[HEIGHT * WIDTH] = {0};
	gfx_triangle(pixels, WIDTH, &c, x[0], y[0], x[1], y[1], x[2], y[2], 1);
	for (int row = 0; row < HEIGHT; row++) {
		double yc = row + 0.5, lo = INFINITY, hi = -INFINITY;
		for (int i = 0; i < 3; i++) {
			int j = (i + 1) % 3;
			if ((yc < y[i]) == (yc < y[j]))
				continue;
			double v = x[i] + (yc - y[i]) * (x[j] - x[i]) / (y[j] - y[i]);
			if (v < lo)
				lo = v;
			if (v > hi)
				hi = v;
		}
		for (int col = 0; col < WIDTH; col++) {
			int want = col >= c.x0 && col < c.x1 && row >= c.y0 && row < c.y1 &&
			           col + 0.5 >= lo && col + 0.5 <= hi;
			if (pixels[row * WIDTH + col] != want) {
				fprintf(stderr, "(%d,%d) (%d,%d) (%d,%d) mismatch at %d,%d\n",
				        x[0], y[0], x[1], y[1], x[2], y[2], col, row);
				return 1;
			}
		}
	}
	return 0;
}

static int coord(int bound) {
	static uint32_t state = 89;
	state = state * 1664525u + 1013904223u;
	return (int)((state >> 8) % (2 * bound + 1)) - bound;
}

int main(void) {
	if (check((int[]){-8192, 8192, 0}, (int[]){-8192, 8192, 16}) ||
	        check((int[]){-30, 40, 12}, (int[]){-30, 40, 12}) ||
	        check((int[]){4, 18, 31}, (int[]){3, 3, 3}))
		return 1;
	for (int i = 0; i < 20000; i++) {
		int bound = i < 10000 ? 45 : i < 18000 ? 8192 : 100000;
		int x[3], y[3];
		for (int j = 0; j < 3; j++) {
			x[j] = coord(bound);
			y[j] = coord(bound);
		}
		if (check(x, y))
			return 1;
	}
	return 0;
}
