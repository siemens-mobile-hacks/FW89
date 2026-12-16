/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>

/* One pre- or post-rotation of 64 or 512 pairs. On failure the decoder discards the scratch output.
 */
typedef int (*dec_aac_rotate)(const int32_t *data, const int32_t *twiddle, int32_t *scratch,
        int shift, unsigned pairs, int post);
typedef int (*dec_aac_fft64)(const int32_t *data, const int32_t *twiddle, int32_t *scratch,
        int exponent);
void dec_aac_dsp_init(dec_aac_rotate rotate, dec_aac_fft64 fft64);
extern const struct dec_backend dec_backend_aac_dsp;
extern const struct dec_backend dec_backend_m4a_dsp;
