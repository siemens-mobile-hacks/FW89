/* SPDX-License-Identifier: MIT */
/*
 * A personality: the board's command values around the shared PCM sequence (the board overlay
 * names it, `[dsp] personality`). The sequence itself is in pcm.c; the values are the stock
 * firmware's (doc/hw/dsp-audio-el71.md facts 1-13, 34, 40-49; dsp-audio-s75.md facts 2-18).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <platform/audio_route.h>

/* DCONF_JTAB records, each a count followed by that many words, back to back. */
struct dsp_jtab {
	const uint16_t *words;
	size_t n;
};

#define DSP_RATE_32K 0x1u
#define DSP_RATE_44K 0x2u
#define DSP_RATE_48K 0x4u

#define DSP_OUT(o) (1u << (o)) /* enum audio_output as a bit */

/* The processing graph the stock player sends for these outputs, channel count and rates. */
struct dsp_graph {
	uint8_t outputs;       /* DSP_OUT() bits */
	uint8_t channels;      /* 1 or 2 */
	uint8_t rates;         /* DSP_RATE_* bits */
	struct dsp_jtab graph; /* records before DCONF_AUX */
	struct dsp_jtab close; /* records after DCONF_AUX */
};

struct dsp_personality {
	const char *name;
	uint16_t lib_mono_word3; /* DCONF_LIB mono form, word 3 */
	const struct dsp_graph *graphs;
	size_t n_graphs;
	struct dsp_jtab after_mic; /* one DCONF_JTAB after DSET_MIC_MODE, sent as is */
	unsigned int volume;       /* the stock player's starting step */
	/* FW89's own DSP code (dsp/flac) may be loaded: P-RAM from P:1A5E, XRAM D:0A00-2A5F and
	 * D:3800-3A7F and shared RAM 0x380-0x55F are free while the stock code plays, but for a
	 * traffic channel's XRAM and the packet channel's shared words (doc/hw/dsp-memory-map.md
	 * facts 25-28). */
	bool fw89_code;
	/* The MIDI synth's graph, sent for both outputs, and its channel count (doc/hw/dsp-midi.md
	 * facts 5-6). */
	struct dsp_jtab midi_graph;
	unsigned int midi_channels;
};

/* The personality by name, NULL if there's none. */
const struct dsp_personality *dsp_personality(const char *name);

/* DSP_RATE_* for 32000, 44100 or 48000; 0 for any other rate. */
unsigned int dsp_rate_bit(unsigned int rate);

/* The first graph that covers the output, channel count and rate, or NULL. */
const struct dsp_graph *dsp_personality_graph(const struct dsp_personality *p,
        enum audio_output output, unsigned int channels, unsigned int rate);

/* The block type in a record header word (bits 6-0). */
#define DSP_JTAB_TYPE(header) ((header) & 0x7Fu)
#define DSP_JTAB_RATE         0x5Bu /* carries the input rate in Hz (S75) */
