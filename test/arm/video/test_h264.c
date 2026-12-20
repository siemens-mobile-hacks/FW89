// SPDX-License-Identifier: MIT
/* Compare the ARM926 full-pel and 4x4 reconstruction paths with scalar pixels. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "libavcodec/h264idct.h"
#include "libavcodec/h264qpel.h"
#include "libavutil/cpu.h"

/* The ARM926 has no optional SIMD extensions for FFmpeg to dispatch to. */
int av_get_cpu_flags(void) {
	return 0;
}

enum { STRIDE = 32, SIZE = 18 * STRIDE };
static _Alignas(16) uint8_t src[SIZE], dst[SIZE], want[SIZE];

static int full_pel(void) {
	H264QpelContext c = {0};
	ff_h264qpel_init_arm(&c, 8);
	qpel_mc_func put = c.put_h264_qpel_pixels_tab[0][0];
	if (!put)
		return 1;
	for (int i = 0; i < SIZE; i++)
		src[i] = (uint8_t)(i * 73 + i * i);
	for (int off = 0; off < 16; off++) {
		for (int step = -STRIDE; step <= STRIDE; step += 2 * STRIDE) {
			int start = step < 0 ? 16 * STRIDE : STRIDE;
			memset(dst, 0xa5, SIZE);
			memset(want, 0xa5, SIZE);
			for (int row = STRIDE; row <= 16 * STRIDE; row += STRIDE)
				memcpy(want + row, src + row + off, 16);
			put(dst + start, src + start + off, step);
			if (memcmp(dst, want, SIZE))
				return 1;
		}
	}
	return 0;
}

static int dc_add(void) {
	_Alignas(4) int16_t block[16] = {0};
	/* Exercise every DC coefficient, including rounding ties and the
	   transition between packed arithmetic and the scalar fallback. */
	for (int coeff = INT16_MIN; coeff <= INT16_MAX; coeff++) {
		int dc = (coeff + 32) >> 6;
		int start = STRIDE + ((coeff & 7) == 0);
		int step = (coeff & 8) ? 8 : 9;
		memset(want, 0x5a, 4 * STRIDE);
		memcpy(dst, want, 4 * STRIDE);
		for (int y = 0; y < 4; y++) {
			for (int x = 0; x < 4; x++) {
				int i = start + y * step + x;
				dst[i] = (uint8_t)(coeff * 37 + y * 97 + x * 61);
				int p = dst[i] + dc;
				want[i] = p < 0 ? 0 : p > 255 ? 255 : p;
			}
		}
		block[0] = coeff;
		ff_h264_idct_dc_add_8_c(dst + start, block, step);
		if (block[0] || memcmp(dst, want, 4 * STRIDE))
			return 1;
	}
	return 0;
}

static int clear_block(void) {
	_Alignas(4) int16_t buf[18];
	for (int off = 0; off < 2; off++) {
		for (int i = 0; i < 18; i++)
			buf[i] = i + 1;
		ff_h264_idct_add_8_c(dst, buf + off, STRIDE);
		for (int i = 0; i < 18; i++) {
			if (buf[i] != (i < off || i >= off + 16 ? i + 1 : 0))
				return 1;
		}
	}
	return 0;
}

int main(void) {
	int copy = full_pel(), dc = dc_add(), clear = clear_block();
	printf("H.264 failures copy=%d dc=%d clear=%d\n", copy, dc, clear);
	return copy || dc || clear;
}
