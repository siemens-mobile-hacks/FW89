/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>

/* A granule of 32 subbands of 18 consecutive samples. A nonzero cookie
 * identifies transformed history on the DSP, with the previous raw granule
 * in history. Otherwise history contains the previous 15 DCT rows, newest
 * first. out points at this channel's first sample.
 * Return nonzero to request ARM fallback without modifying the cookie. */
typedef int (*dec_mp3_window)(const int32_t *blocks, const int32_t *history, const int32_t *window,
        int16_t *out, int channels, unsigned *cookie);
void dec_mp3_dsp_init(dec_mp3_window window);
extern const struct dec_backend dec_backend_mp3_dsp;
