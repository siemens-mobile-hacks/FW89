/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* cos(k pi / 16) sqrt(2), k > 0, and 1 for k = 0; times 2^14. */
extern const uint16_t enc_aan[8];
/* In place, rows then columns. With input samples times 4, coefficient (u, v) comes out as the
   DCT's (JPEG and MPEG-4 normalisation, DC = 8 x mean) times enc_aan[u] enc_aan[v] / 2^23. */
void enc_fdct(int32_t *d);
