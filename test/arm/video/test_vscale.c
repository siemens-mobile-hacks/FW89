// SPDX-License-Identifier: MIT
/* The scaler's ARMv5TE row loops against the map they shortcut: vscale_run_vuy's every word
 * equals luma along_y/row_y and chroma along_c/row_c, for 4:3 reductions of 4:2:0 and 4:2:2
 * rows, aligned (the assembly) and not (the C loop), with widths that leave a tail, and
 * nothing written past the row. Native and 3:2 tests also cover odd chroma widths
 * and unaligned planes in the shared 4:2:0 assembly loop. The native turn
 * covers complete and partial strips, including bottom-up source planes, and the scaled
 * maps every row and column of the table-driven loop.
 * "bench aligned|unaligned N" scales one 320 x 240 picture to 240 x 180 N times (icount.py).
 * "bench vuy|rgb555 N SW DW" chooses the source and destination widths for 4:3 pictures.
 * "bench vuy|rgb555 N turn" turns 320 x 240 to 240 x 320 (native EL71 full screen). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scale.h"

#if !FW89_VSCALE_ARM
#error "This test requires the ARMv5TE scaler"
#endif

static uint8_t g_y[648 * 484 + 8], g_u[328 * 484 + 8], g_v[328 * 484 + 8];
static uint32_t g_out[488 * 484];

static uint32_t rnd(void) {
	static uint32_t s = 0x12345678;
	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return s;
}

static int check_size(int sw, int sh, int cy, int skew, int dw, int dh, bool turn, bool bottom_up);

static int check(int sw, int sh, int cy, int skew, int quarters, bool turn, bool bottom_up) {
	int dw = sw * quarters / 4, dh = sh * quarters / 4;
	return check_size(sw, sh, cy, skew, turn ? sh : dw, turn ? sw : dh, turn, bottom_up);
}

static int check_size(int sw, int sh, int cy, int skew, int dw, int dh, bool turn, bool bottom_up) {
	int ys = (sw + 15) & ~15, cs = ys / 2;
	struct vscale_src s = {g_y + skew, g_u + skew, g_v + skew, ys, cs, sw, sh, 1, cy, false};
	struct vscale_map m = {0};

	for (size_t i = 0; i < sizeof(g_y); i++)
		g_y[i] = (uint8_t)rnd();
	for (size_t i = 0; i < sizeof(g_u); i++) {
		g_u[i] = (uint8_t)rnd();
		g_v[i] = (uint8_t)rnd();
	}
	if (bottom_up) {
		s.y += (sh - 1) * ys;
		s.u += (sh / 2 - 1) * cs;
		s.v += (sh / 2 - 1) * cs;
		s.y_stride = -ys;
		s.c_stride = -cs;
	}
	if (!vscale_map(&m, &s, dw, dh, turn)) {
		printf("FAIL map %dx%d\n", sw, sh);
		return 1;
	}
	memset(g_out, 0xAA, sizeof(g_out));
	vscale_run_vuy(&m, &s, g_out, dw + 3);
	int bad = 0;
	for (int y = 0; y < dh; y++)
		for (int x = 0; x < dw + 3; x++) {
			uint32_t got = g_out[(size_t)y * (dw + 3) + x];
			int c = m.row_c[y] + (x < dw ? m.along_c[x] : 0);
			uint32_t want = x < dw ? (uint32_t)s.y[m.row_y[y] + m.along_y[x]] << 16 |
			                                 (uint32_t)s.u[c] << 8 | s.v[c]
			                       : 0xAAAAAAAAu;
			if (got != want && bad++ < 4)
				printf("FAIL %dx%d cy %d skew %d at %d,%d: %08lx, want %08lx\n", sw, sh, cy,
				        skew, x, y, (unsigned long)got, (unsigned long)want);
		}
	vscale_free(&m);
	return bad != 0;
}

static _Alignas(4) uint16_t rgb_in[244 * 320], rgb_out[242 * 320];

/* Cover every input word, including the block flag, across padded rows. */
static int check_rgb(bool bottom_up) {
	enum { W = 240, H = 320, IN = 244, OUT = 242 };
	struct vscale_src s = {.w = W, .h = H, .y_stride = bottom_up ? -IN : IN,
	        .y = (const uint8_t *)(rgb_in + (bottom_up ? (H - 1) * IN : 0))};
	struct vscale_map m = {.dw = W, .dh = H};
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			rgb_in[y * IN + x] = (uint16_t)(y * W + x);
	memset(rgb_out, 0xaa, sizeof(rgb_out));
	vscale_rgb555(&m, &s, rgb_out, OUT);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < OUT; x++) {
			unsigned c = (bottom_up ? H - 1 - y : y) * W + x;
			unsigned green = (c >> 5) & 31;
			unsigned color = ((c >> 10 & 31) << 11) | ((green * 2 + (green >> 4)) << 5) | (c & 31);
			unsigned want = x < W ? color : 0xaaaa;
			if (rgb_out[y * OUT + x] != want) {
				printf("FAIL RGB555 at %d,%d stride %d\n", x, y, s.y_stride);
				return 1;
			}
		}
	return 0;
}

int main(int argc, char **argv) {
	bool turn = argc == 5 && !strcmp(argv[4], "turn");
	if ((argc == 4 || argc == 6 || turn) && !strcmp(argv[1], "bench")) {
		int sw = argc == 6 ? atoi(argv[4]) : 320, dw = argc == 6 ? atoi(argv[5]) : 240;
		int skew = !strcmp(argv[2], "unaligned"), n = atoi(argv[3]);
		bool rgb = !strcmp(argv[2], "rgb555");
		if (sw < 4 || sw > 320 || dw < 4 || dw > 320 || ((sw | dw) & 3) || n < 1 ||
		        (!rgb && !skew && strcmp(argv[2], "aligned") && strcmp(argv[2], "vuy")))
			return 1;
		struct vscale_src s = {rgb ? (const uint8_t *)rgb_in : g_y + skew, g_u + skew,
		        g_v + skew, sw, sw / 2, sw, sw * 3 / 4, 1, 1, false};
		struct vscale_map m = {0};
		if (!vscale_map(&m, &s, dw, turn ? 320 : dw * 3 / 4, turn))
			return 1;
		for (int i = 0; i < n; i++) {
			if (rgb)
				vscale_rgb555(&m, &s, rgb_out, dw);
			else
				vscale_run_vuy(&m, &s, g_out, dw);
		}
		printf("%08lx\n", (unsigned long)(rgb ? rgb_out[n % dw] : g_out[n % dw]));
		vscale_free(&m);
		return 0;
	}
	static const int sizes[][2] = {
	        {320, 240}, {640, 480}, {176, 144}, {8, 8}, {16, 12}, {24, 4}, {328, 16}, {644, 8}};
	int fails = 0, n = 0;
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		for (int cy = 0; cy < 2; cy++)
			for (int skew = 0; skew < 4; skew++) {
				fails += check(sizes[i][0], sizes[i][1], cy, skew, 3, false, false);
				n++;
			}
	static const int widths[] = {2, 6, 8, 10, 12, 14, 16, 24, 40, 128, 160, 176, 180, 240, 320};
	for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++)
		for (int quarters = 4; quarters <= 6; quarters += 2)
			for (int skew = 0; skew < 4; skew++)
				for (int flip = 0; flip <= 1; flip++) {
					fails += check(widths[i], 90, 1, skew, quarters, false, flip);
					n++;
				}
	static const int turned[][2] = {
	        {320, 240}, {240, 320}, {176, 144}, {2, 16}, {6, 18}, {34, 30}, {18, 14}};
	for (size_t i = 0; i < sizeof(turned) / sizeof(turned[0]); i++)
		for (int skew = 0; skew < 4; skew++)
			for (int flip = 0; flip <= 1; flip++) {
				fails += check(turned[i][0], turned[i][1], 1, skew, 4, true, flip);
				n++;
			}
	/* Any other scale: enlarged with repeated rows, reduced, squeezed to 16:9 and turned. */
	static const int scaled[][5] = {{132, 176, 240, 320, 0}, {176, 144, 240, 196, 0},
	        {160, 120, 320, 240, 0}, {320, 240, 180, 320, 1}, {132, 176, 240, 180, 1},
	        {320, 180, 180, 320, 1}, {322, 242, 37, 53, 0}, {322, 242, 37, 53, 1},
	        {16, 16, 7, 9, 0}, {16, 16, 7, 9, 1}, {30, 20, 90, 60, 1}, {176, 144, 175, 144, 0}};
	for (size_t i = 0; i < sizeof(scaled) / sizeof(scaled[0]); i++)
		for (int skew = 0; skew < 4; skew++)
			for (int flip = 0; flip <= 1; flip++) {
				const int *c = scaled[i];
				fails += check_size(c[0], c[1], 1, skew, c[2], c[3], c[4], flip);
				n++;
			}
	fails += check_rgb(false);
	fails += check_rgb(true);
	n += 2;
	printf("%s vscale VUY and RGB555: %d of %d cases\n", fails ? "FAIL" : "PASS", n - fails, n);
	return fails != 0;
}
