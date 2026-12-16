/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

/* Expand pvmp3's symmetric Q30 table once. Each output phase sees alternating
 * columns from the current and previous 15 DCT blocks. A tap holds its offset
 * in 16-bit words followed by the signed coefficient, low half first. */
static inline void mp3_window_table(uint16_t *dst, const int32_t *w, int start, int count) {
	for (int i = start; i < start + count; i++) {
		int j = i > 16 ? 32 - i : i;
		for (int k = 0; k < 16; k++) {
			int column = (16 + ((k & 1) ? -j : j)) & 31;
			int32_t c;
			if (j == 0)
				c = w[240 + (k / 2) * 3 + (k & 1)];
			else if (j == 16)
				c = (k & 1) ? w[242 + (k / 2) * 3] : 0;
			else {
				int n = k < 8 ? 2 * k : 2 * (15 - k) + 1;
				c = w[(j - 1) * 16 + (n ^ (i > 16))];
				if (k >= 8 && (k & 1) != (i > 16))
					c = -c;
			}
			*dst++ = (uint16_t)(2 * (32 * k + column));
			*dst++ = (uint16_t)c;
			*dst++ = (uint16_t)((uint32_t)c >> 16);
		}
	}
}
