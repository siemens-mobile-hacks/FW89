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
void helix_frame(bool ok);
