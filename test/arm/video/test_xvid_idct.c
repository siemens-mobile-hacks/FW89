// SPDX-License-Identifier: MIT
/* The ARMv5TE Xvid IDCT against FFmpeg's C code: every pixel of put and add, on blocks
 * from the whole int16 range down to sparse and DC-only ones. "bench c|arm|none N" runs
 * N typical blocks through one of them for instruction counts (icount.py). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "libavcodec/idctdsp.h"
#include "libavcodec/xvididct.h"
#include "libavutil/cpu.h"

#if !HAVE_ARMV5TE || defined(__thumb__)
#error "This test requires ARMv5TE code"
#endif

int av_get_cpu_flags(void) {
	return AV_CPU_FLAG_ARMV5TE;
}

static uint8_t clip(int v) {
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

void ff_put_pixels_clamped_c(const int16_t *block, uint8_t *restrict pixels, ptrdiff_t line_size) {
	for (int y = 0; y < 8; y++, pixels += line_size)
		for (int x = 0; x < 8; x++)
			pixels[x] = clip(block[y * 8 + x]);
}

void ff_add_pixels_clamped_c(const int16_t *block, uint8_t *restrict pixels, ptrdiff_t line_size) {
	for (int y = 0; y < 8; y++, pixels += line_size)
		for (int x = 0; x < 8; x++)
			pixels[x] = clip(pixels[x] + block[y * 8 + x]);
}

static uint32_t rng = 2463534242u;

static uint32_t next(void) {
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static int range(int lo, int hi) {
	return lo + (int)(next() % (uint32_t)(hi - lo + 1));
}

/* Coded MPEG-4 blocks: a few low-frequency levels, sometimes a DC alone. */
static void typical(int16_t *b) {
	memset(b, 0, 64 * sizeof(*b));
	int kind = next() % 8;
	if (kind == 0) {
		b[0] = range(-400, 1600);
		return;
	}
	int n = 1 + next() % (kind == 1 ? 24 : 6);
	for (int i = 0; i < n; i++) {
		int row = next() % (kind == 1 ? 8 : 3), col = next() % (kind == 1 ? 8 : 4);
		b[row * 8 + col] = range(-120, 120);
	}
}

static void fill(int16_t *b, int mode) {
	memset(b, 0, 64 * sizeof(*b));
	switch (mode) {
	case 0: /* anything */
		for (int i = 0; i < 64; i++)
			b[i] = (int16_t)next();
		break;
	case 1: /* dequantized MPEG-4 range */
		for (int i = 0; i < 64; i++)
			b[i] = range(-2048, 2047);
		break;
	case 2: /* a few coefficients anywhere */
		for (int n = 1 + next() % 6; n; n--)
			b[next() % 64] = (next() & 1) ? range(-2048, 2047) : (int16_t)next();
		break;
	case 3: /* rows 4-7 empty */
		for (int i = 0; i < 32; i++)
			if (next() & 1)
				b[i] = range(-2048, 2047);
		break;
	case 4: /* DC alone, small values cover the row the C code leaves as it is */
		b[0] = (next() & 1) ? range(-40, 40) : (int16_t)next();
		break;
	default:
		typical(b);
	}
}

static int check(void) {
	_Alignas(16) int16_t block[64], ref[64];
	uint8_t dst[2][24 * 12], want[24 * 12];
	unsigned int failures = 0;

	IDCTDSPContext c;
	ff_xvid_idct_init(&c);
	if (c.idct_put != ff_xvid_idct_put_armv5te || c.idct_add != ff_xvid_idct_add_armv5te) {
		printf("ff_xvid_idct_init did not select the ARMv5TE code\n");
		return 1;
	}
	for (int i = 0; i < 600000; i++) {
		int mode = i % 6, add = (i / 6) & 1, stride = (i & 64) ? 24 : 8 + 16 * (i % 3 == 0);
		int at = 2 * 24 + 1 + (i % 7);
		fill(ref, mode);
		for (unsigned int k = 0; k < sizeof(want); k++)
			want[k] = dst[0][k] = (uint8_t)next();
		memcpy(dst[1], dst[0], sizeof(want));
		memcpy(block, ref, sizeof(block));
		ff_xvid_idct(ref);
		(add ? ff_add_pixels_clamped_c : ff_put_pixels_clamped_c)(ref, want + at, stride);
		(add ? ff_xvid_idct_add_armv5te : ff_xvid_idct_put_armv5te)(dst[1] + at, stride, block);
		if (memcmp(want, dst[1], sizeof(want))) {
			if (failures++ < 5) {
				printf("%s differs: mode %d stride %d\n", add ? "add" : "put", mode, stride);
				for (int k = 0; k < 64; k++)
					printf("%d%c", block[k], k % 8 == 7 ? '\n' : ' ');
			}
		}
	}
	if (failures)
		printf("%u of 600000 blocks differ\n", failures);
	return failures != 0;
}

int main(int argc, char **argv) {
	if (argc < 3 || strcmp(argv[1], "bench"))
		return check();
	int n = atoi(argv[3]);
	_Alignas(16) int16_t block[64];
	static uint8_t frame[64 * 64];
	unsigned int sum = 0;
	for (int i = 0; i < n; i++) {
		typical(block);
		uint8_t *d = frame + (i & 7) * 8 * 64 + (i >> 3 & 7) * 8;
		switch (argv[2][0]) {
		case 'c':
			ff_xvid_idct(block);
			((i & 1) ? ff_add_pixels_clamped_c : ff_put_pixels_clamped_c)(block, d, 64);
			break;
		case 'a':
			((i & 1) ? ff_xvid_idct_add_armv5te : ff_xvid_idct_put_armv5te)(d, 64, block);
			break;
		}
		sum += d[9];
	}
	printf("%u\n", sum);
	return 0;
}
