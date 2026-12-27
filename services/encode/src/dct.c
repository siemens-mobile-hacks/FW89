/* SPDX-License-Identifier: MIT */
/* The JPEG encoder's forward DCT: the AAN factorisation in fixed point. */
#include "dct.h"

const uint16_t enc_aan[8] = {16384, 22725, 21407, 19266, 16384, 12873, 8867, 4520};

#define M(x, k) (((x) * (k)) >> 8)

/* Eight values t0..t7 (the butterflies' first sums and differences) to a row or a column. */
static inline void transform(int32_t *p, int st, int32_t t0, int32_t t1, int32_t t2, int32_t t3,
        int32_t t4, int32_t t5, int32_t t6, int32_t t7) {
	int32_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
	p[0] = t10 + t11;
	p[4 * st] = t10 - t11;
	int32_t z1 = M(t12 + t13, 181);
	p[2 * st] = t13 + z1;
	p[6 * st] = t13 - z1;
	t10 = t4 + t5;
	t11 = t5 + t6;
	t12 = t6 + t7;
	int32_t z5 = M(t10 - t12, 98), z2 = M(t10, 139) + z5, z4 = M(t12, 334) + z5;
	int32_t z3 = M(t11, 181), z11 = t7 + z3, z13 = t7 - z3;
	p[5 * st] = z13 + z2;
	p[3 * st] = z13 - z2;
	p[st] = z11 + z4;
	p[7 * st] = z11 - z4;
}

void enc_fdct(const uint8_t *s, unsigned stride, int32_t *d) {
	int32_t *p = d;
	for (unsigned r = 0; r < 8; r++, s += stride, p += 8) {
		int a = s[0], b = s[7], c = s[1], e = s[6], f = s[2], g = s[5], h = s[3], i = s[4];
		transform(p, 1, (a + b) * 4, (c + e) * 4, (f + g) * 4, (h + i) * 4, (h - i) * 4,
		        (f - g) * 4, (c - e) * 4, (a - b) * 4);
	}
	for (p = d; p < d + 8; p++)
		transform(p, 8, p[0] + p[56], p[8] + p[48], p[16] + p[40], p[24] + p[32], p[24] - p[32],
		        p[16] - p[40], p[8] - p[48], p[0] - p[56]);
	/* The samples' level shift: 128 x 4 x 64, all of it in the mean. */
	d[0] -= 32768;
}
