// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

/* Round sqrt to binary64 on ARM926 without software floating-point division.
 * The reciprocal estimate only predicts digits. Integer remainders determine
 * the final result. */
static inline uint64_t nano_sqrt_bits(uint64_t bits) {
	const uint64_t one = UINT64_C(1) << 52;
	int exp = (int)(bits >> 52);
	uint64_t m = bits & (one - 1);
	if (!(bits << 1))
		return bits;
	if (exp >= 2047)
		return bits == 2047 * one ? bits : UINT64_C(0x7ff8000000000000);
	if (!exp) {
		int shift = __builtin_clzll(m) - 11;
		m <<= shift;
		exp = 1 - shift;
	} else {
		m += one;
	}
	/* sqrt(m << 52) has 53 significant bits. Make the exponent even. */
	exp += 1023;
	m <<= exp & 1;
	uint32_t x = m >> 22; // [1,4) in Q30
	uint32_t y = x < 0x80000000u ? 0x50000000u - (x >> 2) : 0x38000000u - 3 * (x >> 5);
	for (int i = 0; i < 4; i++) {
		uint32_t yy = (uint64_t)y * y >> 30;
		uint32_t xy2 = (uint64_t)x * yy >> 30;
		y = (uint64_t)y * (0xc0000000u - xy2) >> 31;
	}
	/* First find the high 27 bits and their exact remainder. */
	uint32_t hi = (uint64_t)x * y >> 34;
	while ((uint64_t)hi * hi > m)
		--hi;
	while ((uint64_t)(hi + 1) * (hi + 1) <= m)
		++hi;
	uint32_t rem = m - (uint64_t)hi * hi;
	/* The low digits start at rem * 2^25 / hi. Subtract the square
	 * modulo 2^64. The leading terms cancel, leaving a small signed
	 * residual. Each correction changes the square by 2*root +/- 1. */
	uint32_t lo = (uint64_t)rem * y >> 31;
	uint64_t root = ((uint64_t)hi << 26) + lo;
	uint64_t r = ((uint64_t)rem << 52) - ((uint64_t)hi * lo << 27) - (uint64_t)lo * lo;
	while (r >> 63) {
		r += 2 * root - 1;
		--root;
	}
	while (r > 2 * root) {
		r -= 2 * root + 1;
		++root;
	}
	/* The midpoint squared ends in .25, so an exact tie is impossible. */
	return ((uint64_t)((exp >> 1) - 1) << 52) + root + (r > root);
}
