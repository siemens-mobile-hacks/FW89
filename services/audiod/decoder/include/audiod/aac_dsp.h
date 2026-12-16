/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>

/* One pre- or post-rotation of 64 or 512 pairs. On failure the decoder discards the scratch output.
 */
typedef int (*dec_aac_rotate)(const int32_t *data, const int32_t *twiddle, int32_t *scratch,
        int shift, unsigned pairs, int post);
/* 512 selects the radix-2 split, 256 a full long half, 64 the short FFT.
 * All outputs go to independent scratch so a refusal can use ARM input. */
typedef int (*dec_aac_fft)(const int32_t *data, const int32_t *twiddle, int32_t *scratch,
        int exponent, unsigned points);
void dec_aac_dsp_init(dec_aac_rotate rotate, dec_aac_fft fft);
extern const struct dec_backend dec_backend_aac_dsp;
extern const struct dec_backend dec_backend_m4a_dsp;
