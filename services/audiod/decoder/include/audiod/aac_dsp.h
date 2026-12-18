/* SPDX-License-Identifier: MIT */
#pragma once
#include <audiod/decoder.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Runs an AAC-LC synthesis job (audiod/aac_synth.h) on the DSP: 0 with samples words of PCM in
 * pcm, nonzero to have the ARM synthesize the frame. The function may set the job's reset flag.
 * *cookie: 0 for a new synthesis state, then whatever the function stored. job NULL: 0 if a job
 * would run now. See dsp_aac_job() in platform/dsp.h.
 */
typedef int (*dec_aac_job)(uint16_t *job, size_t words, int16_t *pcm, size_t samples,
        unsigned *cookie);
/* aac-dsp and m4a-dsp: Helix with FW89's synthesis (doc/aac-dsp.md); boards without Helix don't
 * have them. */
void dec_aac_dsp_init(dec_aac_job job);
bool dec_aac_dsp_ready(void);
extern const struct dec_backend dec_backend_aac_dsp;
extern const struct dec_backend dec_backend_m4a_dsp;
