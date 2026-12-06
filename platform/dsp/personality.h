/* SPDX-License-Identifier: MIT */
/*
 * A personality: the board's command values around the shared PCM sequence (the board overlay
 * names it, `[dsp] personality`). The sequence itself is in pcm.c; the values are the stock
 * firmware's (doc/hw/dsp-audio-el71.md facts 1-13 and 40-41, dsp-audio-s75.md facts 2-13).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <platform/audio_route.h>

/* DCONF_JTAB records, each a count followed by that many words, back to back. */
struct dsp_jtab {
	const uint16_t *words;
	size_t n;
};

struct dsp_personality {
	const char *name;
	uint16_t lib_mono_word3;   /* DCONF_LIB mono form, word 3 */
	struct dsp_jtab graph[2];  /* by enum audio_output: records before DCONF_AUX */
	struct dsp_jtab close[2];  /* records after DCONF_AUX */
	struct dsp_jtab after_mic; /* one DCONF_JTAB after DSET_MIC_MODE, sent as is */
	unsigned int volume;       /* the stock player's starting step */
};

/* The personality by name, NULL if there's none. */
const struct dsp_personality *dsp_personality(const char *name);

/* The block type in a record header word (bits 6-0) that carries the input rate in Hz. */
#define DSP_JTAB_TYPE(header) ((header) & 0x7Fu)
#define DSP_JTAB_RATE         0x5Bu
