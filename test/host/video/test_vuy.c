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
#include <assert.h>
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
	for (int row = 0; row < dh; row++) {
		for (int x = 0; x < dw; x++) {
			int l = m.row_y[row] + m.along_y[x], c = m.row_c[row] + m.along_c[x];
			uint32_t want = (uint32_t)y[l] << 16 | (uint32_t)u[c] << 8 | v[c];
			CHECK(vuy[row * dw + x] == want, "VUY at %d,%d", x, row);
		}
	}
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

/* The unturned conversion is the reference. Check the turn independently of
 * both packers' traversal order, including padding after each destination row. */
static void test_turn(int w, int h, bool full, bool bottom_up, int pad, int rgb_offset, int zoom) {
	int ys = w + 7, cs = w / 2 + 5, stride = zoom * h + pad;
	size_t ny = (size_t)ys * h, nc = (size_t)cs * (h / 2), n = (size_t)stride * w * zoom;
	uint8_t *data = malloc(ny + 2 * nc);
	uint16_t *plain = malloc((size_t)w * h * sizeof(*plain));
	uint16_t *rgb = malloc((n + rgb_offset) * sizeof(*rgb));
	uint32_t *vuy = malloc(n * sizeof(*vuy));

	for (size_t i = 0; i < ny + 2 * nc; i++)
		data[i] = (uint8_t)(i * 37 + i / 71);
	memset(rgb, 0xA5, (n + rgb_offset) * sizeof(*rgb));
	memset(vuy, 0xA5, n * sizeof(*vuy));
	struct vscale_src s = {data, data + ny, data + ny + nc, ys, cs, w, h, 1, 1, full};
	if (bottom_up) {
		s.y += ny - ys;
		s.u += nc - cs;
		s.v += nc - cs;
		s.y_stride = -ys;
		s.c_stride = -cs;
	}
	struct vscale_map m = {0};
	CHECK(vscale_map(&m, &s, w, h, 0), "plain map");
	vscale_run(&m, &s, plain, w);
	CHECK(vscale_map(&m, &s, zoom * h, zoom * w, 1), "turned map");
	vscale_run(&m, &s, rgb + rgb_offset, stride);
	if (!full)
		vscale_run_vuy(&m, &s, vuy, stride);
	if (rgb_offset)
		CHECK(rgb[0] == 0xA5A5, "RGB prefix");
	for (int y = 0; y < zoom * w; y++) {
		int sx = w - 1 - y / zoom;
		for (int x = 0; x < stride; x++) {
			int i = y * stride + x, sy = x / zoom;
			uint16_t ref = sy < h ? plain[sy * w + sx] : 0xA5A5;
			CHECK(rgb[rgb_offset + i] == ref, "RGB at %d,%d", x, y);
			if (!full) {
				int c = (sy / 2) * s.c_stride + sx / 2;
				uint32_t word = sy < h ? (uint32_t)s.y[sy * s.y_stride + sx] << 16 |
				                                (uint32_t)s.u[c] << 8 | s.v[c]
				                      : 0xA5A5A5A5u;
				CHECK(vuy[i] == word, "VUY at %d,%d", x, y);
			}
		}
	}
	vscale_free(&m);
	free(data);
	free(plain);
	free(rgb);
	free(vuy);
}

/* Unrotated 4:2:0 with reversed input rows, padded output and odd strides. */
static void test_squares(void) {
	uint8_t y[6 * 13], u[3 * 7], v[3 * 7];
	uint16_t plain[6 * 10], scaled[9 * 17 + 1];
	for (size_t i = 0; i < sizeof(y); i++)
		y[i] = (uint8_t)(i * 37);
	for (size_t i = 0; i < sizeof(u); i++) {
		u[i] = (uint8_t)(i * 53);
		v[i] = (uint8_t)(i * 31);
	}
	struct vscale_src s = {y + 5 * 13, u + 2 * 7, v + 2 * 7, -13, -7, 10, 6, 1, 1, true};
	struct vscale_map m = {0};
	CHECK(vscale_map(&m, &s, 10, 6, 0), "plain map");
	vscale_run(&m, &s, plain, 10);
	CHECK(vscale_map(&m, &s, 15, 9, 0), "3:2 map");
	memset(scaled, 0xA5, sizeof(scaled));
	vscale_run(&m, &s, scaled + 1, 17);
	CHECK(scaled[0] == 0xA5A5, "leading padding");
	for (int row = 0; row < 9; row++)
		for (int x = 0; x < 17; x++) {
			int src = (2 * row + 1) / 3 * 10 + (2 * x + 1) / 3;
			uint16_t want = x < 15 ? plain[src] : 0xA5A5;
			CHECK(scaled[1 + row * 17 + x] == want, "3:2 RGB at %d,%d", x, row);
		}

	/* A square of four source pixels maps to 2, 3 or 4 rows and columns.
	   Check the exact DIF words, including the spare byte and row padding. */
	s.full_range = false;
	for (int size = 2; size <= 4; size++) {
		int w = 5 * size, h = 3 * size, stride = w + 2;
		uint32_t out[12 * 22];
		memset(out, 0xA5, sizeof(out));
		CHECK(vscale_map(&m, &s, w, h, 0), "square map");
		vscale_run_vuy(&m, &s, out, stride);
		for (int row = 0; row < h; row++)
			for (int x = 0; x < stride; x++) {
				uint32_t want = 0xA5A5A5A5u;
				if (x < w) {
					int sx = (2 * x + 1) / size, sy = (2 * row + 1) / size;
					int c = sy / 2 * s.c_stride + sx / 2;
					want = (uint32_t)s.y[sy * s.y_stride + sx] << 16 |
					       (uint32_t)s.u[c] << 8 | s.v[c];
				}
				CHECK(out[row * stride + x] == want, "%dx%d at %d,%d", size, size, x, row);
			}
	}

	/* Full-range RGB, both reducing and enlarging the width. A 6 to 7
	   row map contains paired, single and repeated source rows. */
	s.full_range = true;
	s.w = 8;
	CHECK(vscale_map(&m, &s, 8, 6, 0), "plain full-range map");
	vscale_run(&m, &s, plain, 8);
	const int widths[] = {6, 13};
	for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
		int w = widths[i];
		CHECK(vscale_map(&m, &s, w, 7, 0), "full-range map");
		memset(scaled, 0xA5, sizeof(scaled));
		vscale_run(&m, &s, scaled + 1, 17);
		CHECK(scaled[0] == 0xA5A5, "leading RGB padding");
		for (int row = 0; row < 7; row++)
			for (int x = 0; x < 17; x++) {
				int sy = (2 * row + 1) * 3 / 7;
				int sx = (2 * x + 1) * 4 / w;
				uint16_t want = x < w ? plain[sy * 8 + sx] : 0xA5A5;
				CHECK(scaled[1 + row * 17 + x] == want, "width %d at %d,%d", w, x, row);
			}
	}
	vscale_free(&m);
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

static void test_rgb555(int turns, int rgb_offset, int zoom) {
	enum { W = 20, H = 18, PITCH = 24, STRIDE = 46 };
	_Alignas(4) uint16_t src[PITCH * H], dst[STRIDE * 2 * W + 1];
	struct vscale_src s = {.y = (const uint8_t *)src, .y_stride = PITCH, .w = W, .h = H};
	struct vscale_map m = {0};
	int dw = (turns ? H : W) * zoom, dh = (turns ? W : H) * zoom;
	for (int i = 0; i < PITCH * H; i++)
		src[i] = (uint16_t)(i * 43967);
	memset(dst, 0xa5, sizeof(dst));
	CHECK(vscale_map(&m, &s, dw, dh, turns), "RGB555 map");
	vscale_rgb555(&m, &s, dst + rgb_offset, STRIDE);
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < STRIDE; x++) {
			uint16_t want = 0xa5a5;
			if (x < dw) {
				int sx = turns ? W - 1 - y / zoom : x / zoom;
				int sy = turns ? x / zoom : y / zoom;
				int c = src[sy * PITCH + sx];
				int r = c >> 10 & 31, g = c >> 5 & 31, b = c & 31;
				want = (uint16_t)(r << 11 | (g * 2 + g / 16) << 5 | b);
			}
			CHECK(dst[rgb_offset + y * STRIDE + x] == want, "RGB555 at %d,%d", x, y);
		}
	}
	vscale_free(&m);
}

static void test_rgb555_scaled(int sw, int sh, int width, int height, int turns) {
	enum { W = 320, H = 240, PITCH = W + 2, STRIDE = 244 };
	static _Alignas(4) uint16_t src[PITCH * H], got[STRIDE * W], ref[STRIDE * W + 1];
	struct vscale_src s = {.w = sw, .h = sh, .y = (uint8_t *)src, .y_stride = PITCH};
	struct vscale_map m = {0};
	for (int i = 0; i < PITCH * H; i++)
		src[i] = (uint16_t)(i * 173);
	memset(got, 0xa5, sizeof(got));
	memset(ref, 0xa5, sizeof(ref));
	if (!turns)
		s.y_stride--; /* also cover an odd source pitch when scaling */
	CHECK(vscale_map(&m, &s, width, height, turns), "scaled RGB555 map");
	vscale_rgb555(&m, &s, got, STRIDE);
	vscale_rgb555(&m, &s, ref + 1, STRIDE);
	CHECK(!memcmp(got, ref + 1, sizeof(got)), "scaled RGB555 %dx%d", width, height);
	vscale_free(&m);
}

/* The mask is over the picture as it is over RGB565: grays, and a quarter of the picture. */
static void test_over(void) {
	enum { N = 64 };
	uint32_t px[N];
	uint16_t mask[N], was[N], got[N];
	for (int i = 0; i < N; i++) {
		px[i] = (uint32_t)(16 + i * 219 / (N - 1)) << 16 | (uint32_t)(128 + (i % 8 - 4) * 8) << 8 |
		        (uint32_t)(128 + (i % 5 - 2) * 10);
		int g = i * 2 % 64;
		mask[i] = i % 3 ? 0 : (uint16_t)(g >> 1 << 11 | g << 5 | g >> 1);
	}
	vscale_vuy_to_rgb565(px, N, was);
	vscale_vuy_over(px, mask, N);
	vscale_vuy_to_rgb565(px, N, got);
	for (int i = 0; i < N; i++) {
		uint16_t want = mask[i] ? mask[i] : was[i] >> 2 & 0x39e7;
		int r = (got[i] >> 11) - (want >> 11), g = (got[i] >> 5 & 63) - (want >> 5 & 63);
		int b = (got[i] & 31) - (want & 31);
		assert(abs(r) <= 1 && abs(g) <= 2 && abs(b) <= 1);
	}
}

int main(void) {
	test_over();
	test_rgb555_scaled(320, 240, 240, 320, 1);
	test_rgb555_scaled(320, 240, 240, 180, 0);
	test_rgb555_scaled(160, 120, 240, 180, 0);
	test_rgb555_scaled(320, 240, 132, 99, 0);
	test_rgb555_scaled(128, 96, 132, 99, 0);
	for (int turns = 0; turns <= 1; turns++) {
		test_rgb555(turns, 0, 1);
		test_rgb555(turns, 1, 1);
		test_rgb555(turns, 0, 2);
	}
	test_packing(176, 144, 1, 240, 196, 0); /* the stock's case, up */
	test_packing(16, 12, 1, 17, 15, 0); /* each column at least once */
	test_packing(16, 12, 0, 31, 18, 0); /* each column at most twice, 4:2:2 */
	test_packing(160, 120, 1, 240, 180, 0);
	test_packing(160, 90, 1, 240, 135, 0);
	test_packing(88, 72, 1, 132, 108, 0);
	test_squares();
	test_packing(240, 180, 1, 240, 180, 0);
	test_packing(120, 90, 1, 240, 180, 0);
	test_packing(2, 2, 1, 4, 4, 0);
	test_packing(119, 89, 1, 238, 178, 0); /* incomplete final squares */
	test_packing(175, 143, 0, 175, 201, 0);
	test_packing(320, 240, 1, 240, 180, 0); /* 4:3 reduction on EL71 */
	test_packing(176, 144, 0, 132, 183, 0); /* 4:3 reduction with repeated rows */
	test_packing(640, 480, 1, 240, 180, 0); /* down */
	test_packing(320, 240, 1, 240, 320, 1); /* native EL71 full screen */
	test_packing(320, 180, 1, 180, 320, 1); /* short final strip */
	test_packing(240, 180, 1, 240, 320, 1); /* full screen, turned */
	test_packing(176, 144, 0, 132, 108, 1); /* 4:2:2 */
	test_packing(175, 143, 1, 131, 107, 0); /* odd sizes */
	test_turn(320, 240, false, false, 0, 0, 1);
	test_turn(38, 18, false, true, 4, 0, 1); /* partial final strip */
	test_turn(2, 2, true, false, 2, 0, 1);
	test_turn(64, 34, true, true, 4, 0, 1);
	test_turn(42, 20, false, false, 1, 0, 1); /* odd RGB stride */
	test_turn(40, 18, false, false, 2, 1, 1); /* halfword-aligned RGB */
	test_turn(160, 90, false, false, 0, 0, 2);
	test_turn(160, 120, true, true, 2, 0, 2);
	test_turn(38, 18, false, true, 3, 0, 2);
	test_turn(40, 18, false, false, 0, 1, 2);
	test_packing(88, 66, 0, 176, 132, 0);
	test_matrix();
	printf("%s video.vuy\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
