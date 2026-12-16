/* SPDX-License-Identifier: MIT */
/* Arcs must cover exactly the pixel centres selected by the MIDP reference. */
#include "gfx.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>

enum { SCAN = 57, ROWS = 52 };

static bool inside(double dx, double dy, double a, double b) {
	dx /= a;
	dy /= b;
	return dx * dx + dy * dy <= 1.0;
}

static int arc(int x, int y, int w, int h, bool filled, int start, int angle) {
	struct gfx_clip c = {1, 2, SCAN - 2, ROWS - 1};
	int32_t px[SCAN * ROWS] = {0};
	gfx_arc(px, SCAN, &c, x, y, w, h, start, angle, filled, 1);
	double a = w * 0.5, b = h * 0.5;
	int first = angle < 0 ? start + angle : start;
	int sweep = angle < 0 ? -angle : angle;
	double s0 = first * M_PI / 180, s1 = (first + sweep) * M_PI / 180;
	double ax = cos(s0), ay = sin(s0), bx = cos(s1), by = sin(s1);
	for (int j = 0; j < ROWS; j++) {
		for (int i = 0; i < SCAN; i++) {
			double dx = i + 0.5 - x - a, dy = j + 0.5 - y - b;
			bool want = i >= c.x0 && i < c.x1 && j >= c.y0 && j < c.y1 &&
			            inside(dx, dy, a, b) &&
			            (filled || a <= 1 || b <= 1 || !inside(dx, dy, a - 1, b - 1));
			if (want && sweep < 360) {
				double vx = dx / a, vy = dy / b;
				double c = ax * vy - ay * vx;
				want = sweep <= 180 ? c >= 0 && vx * by - vy * bx >= 0
				                    : !(bx * vy - by * vx > 0 && -c > 0);
			}
			if (px[j * SCAN + i] != want) {
				fprintf(stderr, "ellipse %dx%d filled=%d differs at %d,%d\n",
				        w, h, filled, i, j);
				return 1;
			}
		}
	}
	return 0;
}

static int check(int x, int y, int w, int h, bool filled) {
	return arc(x, y, w, h, filled, 30, filled ? 360 : -360);
}

int main(void) {
	for (int w = 2; w <= 32; w += 2)
		for (int start = -360; start <= 360; start += 90)
			for (int angle = -180; angle <= 180; angle += 90)
				if (angle && (arc(-2, 4, w, w + 2, true, start, angle) ||
				        arc(3, -1, w + 8, w, false, start, angle)))
					return 1;
	for (int i = 1; i < 360; i++) {
		/* Include exact axis and diagonal crossings, near-axis pixels, clipping
		 * and the transition from integer to double-precision coverage. */
		if (arc(-3, 3, 33, 33, true, i - 90, 180) ||
		        arc(1, -7, 7 + i % 51, 5 + i % 47, false, 45, -i) ||
		        arc(-490, -478, 1024, 1001, true, 360 - i, i) ||
		        arc(-495, 1, 1025, 90, true, -45, -i))
			return 1;
	}
	for (int w = 1; w <= 64; w++)
		for (int h = 1; h <= 64; h++)
			if (check(-4, -1, w, h, true) || check(1, 2, w, h, false))
				return 1;
	/* Clipped outlined spans with an empty centre on the first and last rows,
	 * and a thin strip through the middle of a much larger ring. */
	if (check(-91, 5, 101, 17, false) || check(1, 2, 52, 49, false) ||
	        check(-1015, 25, 1024, 3, false) || check(-990, 48, 1024, 1, true))
		return 1;
	return check(-501, 1, 1024, 1023, false) || check(-170, -90, 1023, 987, true) ||
	       check(-495, 4, 1025, 1007, false) || check(INT_MIN, INT_MIN, 80, 15, true);
}
