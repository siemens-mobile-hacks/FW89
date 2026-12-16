/* SPDX-License-Identifier: MIT */
#ifndef FW89_SILK_RESAMPLER_ARMV5E_H
#define FW89_SILK_RESAMPLER_ARMV5E_H

#include <stdint.h>

/* Each word holds two signed 16-bit lanes. The caller checks alignment
   once per block. Use memcpy so that the 16-bit array keeps its type. */
static inline __attribute__((always_inline)) opus_int32
silk_pair_armv5e(const opus_int16 *v)
{
    opus_int32 result;
    __builtin_memcpy(&result, __builtin_assume_aligned(v, 4), 4);
    return result;
}

/* Input positions for the three outputs are 0, 2/3 and 1 + 1/3.
   Phases 0 and 8 share the same eight samples. Phase 4 starts at the
   upper halfword of x0 and ends at buf[8]. The last four taps use the
   reversed coefficients of the complementary phase, as in libopus. */
static inline __attribute__((always_inline)) opus_int16
silk_phase_armv5e(const opus_int16 *buf, int phase)
{
    const opus_int16 *forward = silk_resampler_frac_FIR_12[phase];
    const opus_int16 *reverse = silk_resampler_frac_FIR_12[11 - phase];
    opus_int32 c0 = silk_pair_armv5e(forward);
    opus_int32 c1 = silk_pair_armv5e(forward + 2);
    opus_int32 c2 = silk_pair_armv5e(reverse + 2);
    opus_int32 c3 = silk_pair_armv5e(reverse);
    opus_int32 x0 = silk_pair_armv5e(buf);
    opus_int32 x1 = silk_pair_armv5e(buf + 2);
    opus_int32 x2 = silk_pair_armv5e(buf + 4);
    opus_int32 x3 = silk_pair_armv5e(buf + 6);
    opus_int32 sum;
#define PHASE_MUL(bits, x, y) \
    __asm__("smul" #bits " %0, %1, %2" : "=r"(sum) : "r"(x), "r"(y))
#define PHASE_ADD(bits, x, y) \
    __asm__("smla" #bits " %0, %1, %2, %0" : "+r"(sum) : "r"(x), "r"(y))
    if (phase != 4) {
        PHASE_MUL(bb, x0, c0);
        PHASE_ADD(tt, x0, c0);
        PHASE_ADD(bb, x1, c1);
        PHASE_ADD(tt, x1, c1);
        PHASE_ADD(bt, x2, c2);
        PHASE_ADD(tb, x2, c2);
        PHASE_ADD(bt, x3, c3);
        PHASE_ADD(tb, x3, c3);
    } else {
        PHASE_MUL(tb, x0, c0);
        PHASE_ADD(bt, x1, c0);
        PHASE_ADD(tb, x1, c1);
        PHASE_ADD(bt, x2, c1);
        PHASE_ADD(tt, x2, c2);
        PHASE_ADD(bb, x3, c2);
        PHASE_ADD(tt, x3, c3);
        PHASE_ADD(bb, buf[8], c3);
    }
#undef PHASE_MUL
#undef PHASE_ADD
    return (opus_int16)silk_SAT16(silk_RSHIFT_ROUND(sum, 15));
}
#endif
