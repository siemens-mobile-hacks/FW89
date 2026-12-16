/* SPDX-License-Identifier: MIT */
/*
 * A personality: what the DSP manager needs to know of a board's stock DSP code beyond the audio
 * script (the board overlay names it, `[dsp] personality`). The players' command sequences are
 * the stock script's (platform/dsp/routing.c, D85).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct dsp_personality {
	const char *name;
	unsigned int volume; /* the stock player's starting step */
	/* FW89's own DSP code (dsp/flac) may be loaded: P-RAM from P:1A5E, XRAM D:0A00-2A5F and
	 * D:3800-3A7F and shared RAM 0x380-0x55F are free while the stock code plays, but for a
	 * traffic channel's XRAM and the packet channel's shared words (doc/hw/dsp-memory-map.md
	 * facts 25-28). */
	bool fw89_code;
	/* Compact personality supports the smaller MP3 window program alone. */
	bool mp3_only;
	/* The synth's channel count, the script's SampleChn for it (doc/hw/dsp-midi.md fact 6). */
	unsigned int midi_channels;
};

/* The personality by name, NULL if there's none. */
const struct dsp_personality *dsp_personality(const char *name);
