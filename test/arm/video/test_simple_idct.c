// SPDX-License-Identifier: MIT
/* ARMv5TE simple IDCT, including sparse rows and both one-dimensional paths. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "libavcodec/arm/idctdsp_arm.h"

/* Fixed-point cosine basis, indexed by output position and frequency.
 * The remaining four rows are reflections with the odd terms negated. */
static const int16_t basis[4][8] = {
        {16383, 22725, 21407, 19266, 16383, 12873, 8867, 4520},
        {16383, 19266, 8867, -4520, -16383, -22725, -21407, -12873},
        {16383, 12873, -8867, -22725, -16383, 4520, 21407, 19266},
        {16383, 4520, -21407, -12873, 16383, 19266, -8867, -22725},
};

static int16_t sample(const int16_t *in, int step, int pos) {
	const int16_t *weights = basis[pos < 4 ? pos : 7 - pos];
	/* ARM multiply-accumulate wraps at 32 bits. */
	uint32_t sum = step == 1 ? 1024 : 32 * 16383;
	for (int i = 0; i < 8; i++) {
		int product = weights[i] * in[i * step];
		sum += pos >= 4 && (i & 1) ? -product : product;
	}
	return (int32_t)sum >> (step == 1 ? 11 : 20);
}

static void reference(const int16_t *input, int16_t *out) {
	int16_t rows[64];
	for (int y = 0; y < 8; y++) {
		const int16_t *row = input + 8 * y;
		int ac = 0;
		for (int i = 1; i < 8; i++)
			ac |= row[i];
		for (int x = 0; x < 8; x++)
			rows[y * 8 + x] = ac ? sample(row, 1, x) : row[0] * 8;
	}
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++)
			out[8 * y + x] = sample(rows + x, 8, y);
}

static uint32_t rng = 1;

static uint32_t next(void) {
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static int check(const IDCTDSPContext *dsp, const int16_t *input, int n) {
	_Alignas(16) int16_t block[64];
	int16_t expected[64];
	reference(input, expected);
	memcpy(block, input, sizeof(block));
	dsp->idct(block);
	if (memcmp(block, expected, sizeof(block)))
		return 1;

	_Alignas(4) uint8_t got[8 * 20], want[8 * 20];
	int stride = n & 1 ? 20 : 14;
	int start = n & 2 ? 4 : 2;
	if (n & 4) {
		start += 7 * stride;
		stride = -stride;
	}
	for (int add = 0; add < 2; add++) {
		for (unsigned i = 0; i < sizeof(got); i++)
			got[i] = want[i] = next();
		for (int y = 0; y < 8; y++) {
			for (int x = 0; x < 8; x++) {
				int i = start + stride * y + x;
				int v = expected[8 * y + x] + (add ? want[i] : 0);
				want[i] = v < 0 ? 0 : v > 255 ? 255 : v;
			}
		}
		memcpy(block, input, sizeof(block));
		(add ? dsp->idct_add : dsp->idct_put)(got + start, stride, block);
		if (memcmp(got, want, sizeof(got)))
			return 2 + add;
	}
	return 0;
}

int main(void) {
	IDCTDSPContext dsp = {0};
	AVCodecContext av = {0};
	ff_idctdsp_init_armv5te(&dsp, &av, 0);
	for (int n = 0; n < 16384; n++) {
		int16_t input[64] = {0};
		int kind = (n >> 3) % 8;
		for (int i = 0; kind != 6 && i < 64; i++) {
			if ((kind == 0 && i) || (kind == 1 && i > 7) || (kind == 2 && i % 8) ||
			        (kind == 3 && i != (n >> 6) % 64) || (kind == 4 && next() % 5))
				continue;
			input[i] = kind == 5 ? (int)(next() % 4096) - 2048 : (int16_t)next();
		}
		if (kind == 6) {
			/* Both axes active without any interior coefficients. */
			input[1 + next() % 7] = INT16_MIN;
			input[8 * (1 + next() % 7)] = INT16_MAX;
		}
		int error = check(&dsp, input, n);
		if (error) {
			printf("block %d failed in %s\n", n, error == 1 ? "idct" : error == 2 ? "put" : "add");
			return 1;
		}
	}
	/* Force the full two-dimensional path at both ends of the clip table.
	 * Wrapping the column sum through INT32_MAX flips +2047 to -2048. */
	for (int edge = 0; edge < 2; edge++) {
		_Alignas(16) int16_t block[64] = {
		        [0] = 4000, [8] = 3000, [16] = 3000, [24] = 3000, [32] = edge ? 775 : 766, [41] = 1};
		int16_t expected[64];
		reference(block, expected);
		_Alignas(4) uint8_t dst[64];
		memset(dst, edge ? 0 : 255, sizeof(dst));
		dsp.idct_add(dst, 8, block);
		if (expected[0] != (edge ? -2048 : 2047) || dst[0] != (edge ? 0 : 255)) {
			printf("clip boundary %d failed\n", edge);
			return 1;
		}
	}
	return 0;
}
