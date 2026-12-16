/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>

/* A granule of 18 blocks plus 15 blocks of history, newest first. The output
 * points at this channel's first sample. A nonzero cookie means the 15 rows
 * are raw and the DSP owns their DCTs. Zero means they are transformed.
 * Return nonzero to request ARM fallback without modifying the cookie. */
typedef int (*dec_mp3_window)(
        const int32_t *blocks, const int32_t *window, int16_t *out, int channels, unsigned *cookie);
void dec_mp3_dsp_init(dec_mp3_window window);
extern const struct dec_backend dec_backend_mp3_dsp;
