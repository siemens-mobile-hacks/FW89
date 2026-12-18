/* SPDX-License-Identifier: MIT */
/* Helix's MP3 decoder with FW89's synthesis (doc/mp3-dsp.md), for the mp3-dsp backend. */
#pragma once

#include <stdint.h>

#include "audiod/decoder.h"

struct mp3_dsp;

struct mp3_dsp *mp3_dsp_new(void);
void mp3_dsp_free(struct mp3_dsp *d);
/* Before the first frame of a Helix decoder instance, and after each new one (seeking). */
void mp3_dsp_attach(struct mp3_dsp *d, void *helix);
/* Direct output (dec_set_direct()); sink NULL: PCM. The synthesis starts afresh. */
void mp3_dsp_direct(struct mp3_dsp *d, dec_direct_sink sink, void *ctx);
/* Before each MP3Decode(): the frame's PCM, granule after granule, and for direct output the
 * frames the decoder keeps, [front, front + keep), and its channels. */
void mp3_dsp_frame(struct mp3_dsp *d, int16_t *pcm, unsigned front, unsigned keep,
        unsigned channels);
/* After MP3Decode() of a frame of samples per channel: for direct output, the granules that
 * didn't come (a frame that failed) play their frames as silence. */
void mp3_dsp_frame_end(struct mp3_dsp *d, unsigned samples);
