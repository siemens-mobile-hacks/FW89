/* SPDX-License-Identifier: MIT */
#ifndef FW89_M3G_FIXED_H
#define FW89_M3G_FIXED_H

#include <stdint.h>

/* floor(2^61 / d) for 2^30 <= d < 2^31. Treat d as Q30 and its
 * reciprocal x as Q31. The chord (3 - d) / 2 overestimates by at most
 * 1/8 relative. Scaling it by 15/16 bounds the initial error by 1/16
 * before rounding. Three Newton steps x *= 2 - x*d square the error
 * each time. In Q31, 2 - t is unsigned 0 - t. Finally compare against
 * the full numerator to correct the last unit of integer rounding. */
static inline uint32_t reciprocal61(uint32_t d) {
	uint32_t x = 0xc0000000u - d;
	x -= x >> 4;
	for (int i = 0; i < 3; i++) {
		uint32_t t = (uint32_t)(((uint64_t)x * d) >> 30);
		x = (uint32_t)(((uint64_t)x * (0u - t)) >> 31);
	}
	const uint64_t n = (uint64_t)1 << 61;
	uint64_t p = (uint64_t)x * d;
	if (p > n)
		return x - 1;
	return x + (n - p >= d);
}

/* floor((2^32 - 1) / d) for 2^15 <= d < 2^16. The shift gives
 * floor(2^32 / d). Only 2^15 divides 2^32 exactly in this interval. */
static inline uint32_t span_reciprocal(uint32_t d) {
	return (reciprocal61(d << 15) >> 14) - (d == 32768);
}

#endif
