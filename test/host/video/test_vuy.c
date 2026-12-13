/* SPDX-License-Identifier: MIT */
/*
 * The packing for the DIF's colour conversion (services/video/src/scale.c, prototype "yuv"):
 *  - vscale_run_vuy writes 0x00YYUUVV with the same nearest-neighbour pick as vscale_run, so
 *    vscale_vuy_to_rgb565 of its words equals vscale_run exactly (scaled up, down and turned,
 *    4:2:0 and 4:2:2 chroma);
 *  - the DIF's matrix with the stock EL71's values (doc/hw/display.md facts 53, 60, 66: Q7
 *    coefficients, the sum shifted right by 7, clamped), then the bit map's truncation to RGB565,
 *    is within one RGB565 step of the CPU's conversion for every video-level Y, U, V; the counts
 *    of differences are printed for the spike report.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scale.h"

static int failures;

#define CHECK(cond, ...)                                \
	do {                                                \
		if (!(cond)) {                                  \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);                        \
			printf("\n");                               \
			failures++;                                 \
		}                                               \
	} while (0)

static const uint32_t coeff[3] = {0x09540800u, 0x095F3B98u, 0x095000CCu};
static const uint32_t offset = 0x01020080u;

static int field(uint32_t reg, unsigned int col) {
	int v = (int)(reg >> (10 * col) & 0x3FF);
	return v >= 512 ? v - 1024 : v;
}

static uint16_t dif(uint32_t w) {
	uint32_t rgb = 0;
	for (unsigned int row = 0; row < 3; row++) {
		int sum = 0;
		for (unsigned int col = 0; col < 3; col++)
			sum += field(coeff[row], col) * ((int)(w >> (8 * col) & 0xFF) - field(offset, col));
		sum >>= 7;
		rgb |= (uint32_t)(sum < 0 ? 0 : sum > 255 ? 255 : sum) << (8 * row);
	}
	return (uint16_t)((rgb >> 8 & 0xF800) | (rgb >> 5 & 0x7E0) | (rgb >> 3 & 0x1F));
}

static void test_packing(int sw, int sh, int cy, int dw, int dh, int turns) {
	const int cw = (sw + 1) / 2, ch = cy ? (sh + 1) / 2 : sh;
	uint8_t *y = malloc((size_t)sw * sh), *u = malloc((size_t)cw * ch),
	        *v = malloc((size_t)cw * ch);
	uint16_t *rgb = malloc((size_t)dw * dh * 2), *back = malloc((size_t)dw * dh * 2);
	uint32_t *vuy = malloc((size_t)dw * dh * 4);

	for (int i = 0; i < sw * sh; i++)
		y[i] = (uint8_t)(16 + (i * 37 + i / sw * 11) % 220);
	for (int i = 0; i < cw * ch; i++) {
		u[i] = (uint8_t)(16 + (i * 53) % 225);
		v[i] = (uint8_t)(16 + (i * 29 + 7) % 225);
	}
	struct vscale_src s = {y, u, v, sw, cw, sw, sh, 1, cy, false};
	struct vscale_map m = {0};
	CHECK(vscale_map(&m, &s, dw, dh, turns), "map");
	vscale_run(&m, &s, rgb, dw);
	vscale_run_vuy(&m, &s, vuy, dw);
	vscale_vuy_to_rgb565(vuy, dw * dh, back);
	CHECK(!memcmp(rgb, back, (size_t)dw * dh * 2), "%dx%d -> %dx%d turns %d: CPU from VUY differs",
	        sw, sh, dw, dh, turns);
	/* The words hold the source's bytes: the top-left pixel (no turn) is the first sample. */
	if (!turns)
		CHECK(vuy[0] >> 24 == 0, "top byte 0x%08x", (unsigned)vuy[0]);
	vscale_free(&m);
	free(y);
	free(u);
	free(v);
	free(rgb);
	free(back);
	free(vuy);
}

static void test_matrix(void) {
	/* Every video-level triple: Y 16-235, U and V 16-240. */
	unsigned long n = 0, equal = 0, worst = 0, steps[3][3] = {{0}};
	for (int yy = 16; yy <= 235; yy++) {
		for (int uu = 16; uu <= 240; uu++) {
			for (int vv = 16; vv <= 240; vv++) {
				uint32_t w = (uint32_t)yy << 16 | (uint32_t)uu << 8 | (uint32_t)vv;
				uint16_t cpu, d = dif(w);
				vscale_vuy_to_rgb565(&w, 1, &cpu);
				n++;
				equal += cpu == d;
				const int sh[3] = {11, 5, 0}, mask[3] = {31, 63, 31};
				for (int c = 0; c < 3; c++) {
					int diff = abs((d >> sh[c] & mask[c]) - (cpu >> sh[c] & mask[c]));
					steps[c][diff > 2 ? 2 : diff]++;
					if ((unsigned long)diff > worst)
						worst = (unsigned long)diff;
				}
			}
		}
	}
	printf("vuy: %lu video-level triples, %lu (%.1f %%) the same RGB565 on the DIF and the CPU\n",
	        n, equal, 100.0 * (double)equal / (double)n);
	static const char names[3] = {'R', 'G', 'B'};
	for (int c = 0; c < 3; c++)
		printf("vuy: %c: %.1f %% equal, %.1f %% one step apart, %lu more\n", names[c],
		        100.0 * (double)steps[c][0] / (double)n, 100.0 * (double)steps[c][1] / (double)n,
		        steps[c][2]);
	CHECK(worst <= 1, "a colour %lu RGB565 steps apart", worst);
	CHECK(dif(0x108080u) == 0x0000 && dif(0xEB8080u) == 0xFFFF, "black or white");
}

int main(void) {
	test_packing(176, 144, 1, 240, 196, 0); /* the stock's case, up */
	test_packing(240, 180, 1, 240, 180, 0);
	test_packing(640, 480, 1, 240, 180, 0); /* down */
	test_packing(240, 180, 1, 240, 320, 1); /* full screen, turned */
	test_packing(176, 144, 0, 132, 108, 1); /* 4:2:2 */
	test_packing(175, 143, 1, 131, 107, 0); /* odd sizes */
	test_matrix();
	printf("%s video.vuy\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
