/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>

/* One pre- or post-rotation of 64 or 512 pairs. On failure the decoder discards the scratch output.
 */
typedef int (*dec_aac_rotate)(const int32_t *data, const int32_t *twiddle, int32_t *scratch,
        int shift, unsigned pairs, int post);
void dec_aac_dsp_init(dec_aac_rotate rotate);
extern const struct dec_backend dec_backend_aac_dsp;
extern const struct dec_backend dec_backend_m4a_dsp;
