// SPDX-License-Identifier: MIT
/* The scaler's ARMv5TE row loops against the map they shortcut: vscale_run_vuy's every word
 * equals luma along_y/row_y and chroma along_c/row_c, for 4:3 reductions of 4:2:0 and 4:2:2
 * rows, aligned (the assembly) and not (the C loop), with widths that leave a tail, and
 * nothing written past the row.
 * "bench aligned|unaligned N" scales one 320 x 240 picture to 240 x 180 N times (icount.py). */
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

static int check(int sw, int sh, int cy, int skew) {
	int dw = sw * 3 / 4, dh = sh * 3 / 4;
	int ys = (sw + 15) & ~15, cs = ys / 2;
	struct vscale_src s = {g_y + skew, g_u + skew, g_v + skew, ys, cs, sw, sh, 1, cy, false};
	struct vscale_map m = {0};

	for (size_t i = 0; i < sizeof(g_y); i++)
		g_y[i] = (uint8_t)rnd();
	for (size_t i = 0; i < sizeof(g_u); i++) {
		g_u[i] = (uint8_t)rnd();
		g_v[i] = (uint8_t)rnd();
	}
	if (!vscale_map(&m, &s, dw, dh, 0)) {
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

int main(int argc, char **argv) {
	if (argc == 4 && !strcmp(argv[1], "bench")) {
		int skew = strcmp(argv[2], "aligned") ? 1 : 0, n = atoi(argv[3]);
		struct vscale_src s = {g_y + skew, g_u + skew, g_v + skew, 320, 160, 320, 240, 1, 1, false};
		struct vscale_map m = {0};
		if (!vscale_map(&m, &s, 240, 180, 0))
			return 1;
		for (int i = 0; i < n; i++)
			vscale_run_vuy(&m, &s, g_out, 240);
		printf("%08lx\n", (unsigned long)g_out[n % 240]);
		return 0;
	}
	static const int sizes[][2] = {
	        {320, 240}, {640, 480}, {176, 144}, {8, 8}, {16, 12}, {24, 4}, {328, 16}, {644, 8}};
	int fails = 0, n = 0;
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		for (int cy = 0; cy < 2; cy++)
			for (int skew = 0; skew < 4; skew++) {
				fails += check(sizes[i][0], sizes[i][1], cy, skew);
				n++;
			}
	printf("%s vscale 4:3 VUY: %d of %d cases\n", fails ? "FAIL" : "PASS", n - fails, n);
	return fails != 0;
}
