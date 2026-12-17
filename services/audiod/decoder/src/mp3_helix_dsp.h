/* SPDX-License-Identifier: MIT */
/* Helix's MP3 decoder with FW89's synthesis (doc/mp3-dsp.md), for the mp3-dsp backend. */
#pragma once

#include <stdint.h>

struct mp3_dsp;

struct mp3_dsp *mp3_dsp_new(void);
void mp3_dsp_free(struct mp3_dsp *d);
/* Before the first frame of a Helix decoder instance, and after each new one (seeking). */
void mp3_dsp_attach(struct mp3_dsp *d, void *helix);
/* Before each MP3Decode(): the frame's PCM, granule after granule. */
void mp3_dsp_frame(struct mp3_dsp *d, int16_t *pcm);
