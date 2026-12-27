/* SPDX-License-Identifier: MIT */
#ifndef FW89_MIDI_PCM_H
#define FW89_MIDI_PCM_H

#include "midi/midi.h"

void midi_pcm_slot(const struct midi_synth *s, struct midi_pcm *pcm, unsigned rate,
        int16_t *out, unsigned count);

#endif
