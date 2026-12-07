/* SPDX-License-Identifier: MIT */
/* The C model of the DSP FLAC decoder (flacmodel.c), for audiod/flac_dsp.h's ops. */
#pragma once

#include <stdint.h>

#include "audiod/flac_dsp.h"

struct flacmodel {
	uint32_t frames;       /* frames offered */
	uint32_t refuse_every; /* refuse every Nth frame (0: none), to exercise the fallback */
};

long flacmodel_frame(void *ctx, const struct dec_flac_frame *f, int16_t *pcm);
