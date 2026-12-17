/* SPDX-License-Identifier: MIT */
#pragma once

#include "audiod/decoder.h"

/* Explicit benchmark choices only. Never registered for ordinary playback. */
extern const struct dec_backend dec_helix_mp3;
extern const struct dec_backend dec_helix_aac;

/* Sampled from the command thread only between plays. */
struct helix_stats {
	unsigned frames, errors;
};
struct helix_stats helix_stats_read(void);
void helix_frame(bool ok);
