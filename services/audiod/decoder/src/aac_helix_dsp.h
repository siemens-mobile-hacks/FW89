/* SPDX-License-Identifier: MIT */
/* Helix's AAC decoder with FW89's synthesis (doc/aac-dsp.md), for aac-dsp and m4a-dsp. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "audiod/decoder.h"

struct aac_dsp;

struct aac_dsp *aac_dsp_new(void);
void aac_dsp_free(struct aac_dsp *d);
/* Before the first frame of a Helix decoder, and after each flush (seeking). */
void aac_dsp_attach(struct aac_dsp *d, void *helix, unsigned channels);
/* Direct output (dec_set_direct()); sink NULL: PCM. The synthesis starts afresh. */
void aac_dsp_direct(struct aac_dsp *d, dec_direct_sink sink, void *ctx);
/* Before each AACDecode(): the frames the decoder keeps of the frame, [front, front + keep). */
void aac_dsp_frame(struct aac_dsp *d, unsigned front, unsigned keep);
/* After AACDecode(): for direct output, a frame without a job (it failed) plays silence. */
void aac_dsp_frame_end(struct aac_dsp *d);
