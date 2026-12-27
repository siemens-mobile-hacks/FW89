/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* cos(k pi / 16) sqrt(2), k > 0, and 1 for k = 0; times 2^14. */
extern const uint16_t enc_aan[8];
/* The 8x8 samples at s less 128. Coefficient (u, v) comes out as the DCT's (JPEG normalisation,
   DC = 8 x mean) times enc_aan[u] enc_aan[v] / 2^23. */
void enc_fdct(const uint8_t *s, unsigned stride, int32_t *d);
