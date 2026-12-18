/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Runs an MP3 synthesis job (audiod/mp3_synth.h) on the DSP: 0 with samples words of PCM in
 * pcm, nonzero to have the ARM synthesize the granule. The function may set the job's reset
 * flag. *cookie: 0 for a new synthesis state, then whatever the function stored (it identifies
 * the state the DSP holds). job NULL: 0 if a job would run now. See dsp_mp3_granule() in
 * platform/dsp.h.
 */
typedef int (*dec_mp3_granule)(uint16_t *job, size_t words, int16_t *pcm, size_t samples,
        unsigned *cookie);
/* mp3-dsp: Helix with FW89's synthesis; boards without Helix don't have it. */
void dec_mp3_dsp_init(dec_mp3_granule granule);
bool dec_mp3_dsp_ready(void);
extern const struct dec_backend dec_backend_mp3_dsp;
