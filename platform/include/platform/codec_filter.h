/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Built-ins call these directly. Packaged codecs receive the same functions
 * on first open. False leaves output untouched for the software path. */
typedef bool amr_pitch_fn(const int16_t *coeff, unsigned taps, int16_t *exc, unsigned history,
        unsigned samples);
/* Write only the lags in [first, lags). */
typedef bool aac_corr_fn(const int16_t *in, int32_t *out, unsigned samples, unsigned lags,
        unsigned first);

amr_pitch_fn dsp_amr_pitch;
aac_corr_fn dsp_aac_correlate;
