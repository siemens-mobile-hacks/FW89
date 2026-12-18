/* SPDX-License-Identifier: MIT */
/* The S66 0602 audio path shared by the IMA player and the MIDI synth (doc/hw/sgold-s66-dsp.md). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SGOLD_PIPE_CONFIG 2
#define SGOLD_PIPE_OUTPUT 4

/* One mailbox command; 0 when the DSP answers with the negated command. */
int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t nwords);
/* The stock's output set-up up to the start, for 16 kHz PCM or the 32 kHz synth. */
int sgold_audio_setup(bool midi);
/* Command 25 with the output clock on (start) or off. */
int sgold_audio_clock(unsigned int pipe, bool on, bool midi);
/* The stock's idle configuration after a stop. */
int sgold_audio_idle(void);
bool sgold_audio_route_ok(void);
/* Attaches the DSP's request interrupt (once) and enables or disables it. */
int sgold_audio_irq(bool on);

/* Called from the request interrupt while the IMA player isn't running. */
void sgold_midi_request(void);
bool sgold_ima_running(void);
