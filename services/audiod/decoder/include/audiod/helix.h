/* SPDX-License-Identifier: MIT */
#pragma once

#include "audiod/decoder.h"

extern const struct dec_backend dec_helix_m4a;
extern const struct dec_backend dec_helix_mp3;
extern const struct dec_backend dec_helix_aac;

/* Sampled from the command thread only between plays. */
struct helix_stats {
	unsigned frames, errors;
};
struct helix_stats helix_stats_read(void);
/* Whether a Helix allocation is in fast memory (SGOLD's SRAM; elsewhere all count as fast), and
 * whether that memory is free for a decoder. */
bool helix_is_fast(const void *ptr);
bool helix_fast_free(void);
/* Around one decoder's allocation, which gets the fast memory if that is free. */
void helix_fast_begin(void);
void helix_fast_end(void);
void helix_frame(bool ok);

/* Lower the gain of a stereo AAC-LC access unit without re-encoding it. Returns
 * the new length and points data at the result, valid until the next call, or
 * zero if PCM is needed. Start with a NULL context and free() it at the end. */
struct aac_gain;
size_t aac_gain_apply(struct aac_gain **ctx, unsigned rate, uint16_t gain,
        const uint8_t **data, size_t bytes);
