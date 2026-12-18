/* SPDX-License-Identifier: MIT */
/* test_s66's stand-in for tools/sgold/ntc.py's header: a table of the right shape that isn't the
 * stock's (its hash differs), so FW89 has no temperature and never charges. */
#pragma once
#define FW89_SGOLD_NTC_BUILTIN 1
#include <stdint.h>
#ifdef FW89_SGOLD_NTC_IMPLEMENTATION
#define V(i) (uint8_t)((4000 - 30 * (i)) & 0xFF), (uint8_t)((4000 - 30 * (i)) >> 8)
#define V10(i) V(i), V(i + 1), V(i + 2), V(i + 3), V(i + 4), V(i + 5), V(i + 6), V(i + 7), V(i + 8), V(i + 9)
static const uint8_t fw89_sgold_ntc[] __attribute__((aligned(2))) = {V10(0), V10(10), V10(20),
        V10(30), V10(40), V10(50), V10(60), V10(70), V10(80), V10(90), V10(100)};
#undef V10
#undef V
#endif
