/* SPDX-License-Identifier: MIT */
/* Full arcs must cover exactly the pixel centres selected by the MIDP reference. */
#include "gfx.h"
#include <limits.h>
#include <stdio.h>

enum { SCAN = 57, ROWS = 52 };

static bool inside(double dx, double dy, double a, double b) {
	dx /= a;
	dy /= b;
	return dx * dx + dy * dy <= 1.0;
}

static int check(int x, int y, int w, int h, bool filled) {
	struct gfx_clip c = {1, 2, SCAN - 2, ROWS - 1};
	int32_t px[SCAN * ROWS] = {0};
	gfx_arc(px, SCAN, &c, x, y, w, h, 30, filled ? 360 : -360, filled, 1);
	double a = w * 0.5, b = h * 0.5;
	for (int j = 0; j < ROWS; j++) {
		for (int i = 0; i < SCAN; i++) {
			double dx = i + 0.5 - x - a, dy = j + 0.5 - y - b;
			bool want = i >= c.x0 && i < c.x1 && j >= c.y0 && j < c.y1 &&
			            inside(dx, dy, a, b) &&
			            (filled || a <= 1 || b <= 1 || !inside(dx, dy, a - 1, b - 1));
			if (px[j * SCAN + i] != want) {
				fprintf(stderr, "ellipse %dx%d filled=%d differs at %d,%d\n",
				        w, h, filled, i, j);
				return 1;
			}
		}
	}
	return 0;
}

int main(void) {
	for (int w = 1; w <= 64; w++)
		for (int h = 1; h <= 64; h++)
			if (check(-4, -1, w, h, true) || check(1, 2, w, h, false))
				return 1;
	return check(-501, 1, 1024, 1023, false) || check(-170, -90, 1023, 987, true) ||
	       check(-495, 4, 1025, 1007, false) || check(INT_MIN, INT_MIN, 80, 15, true);
}
