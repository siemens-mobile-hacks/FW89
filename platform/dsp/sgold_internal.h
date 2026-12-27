/* SPDX-License-Identifier: MIT */
/* The S66 0602 audio path shared by the IMA player and the MIDI synth (doc/hw/sgold-s66-dsp.md). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SGOLD_PIPE_CONFIG 2
#define SGOLD_PIPE_OUTPUT 4

/* One mailbox command; 0 when the DSP answers with the negated command, -EIO also while it is hung: the next
 * dsp_init() restarts it. */
int sgold_transfer(unsigned int pipe, const uint16_t *words, size_t nwords);
/* The same to a DSP that counts as hung, while it is being restarted. */
int sgold_transfer_now(unsigned int pipe, const uint16_t *words, size_t nwords);
/* The same with the stock's words at an offset of the S66 v34, behind the length and, for command 2B,
 * the record's header; -EINVAL outside the route block that the image carries. */
int sgold_route_table(uint16_t cmd, uint16_t selector, unsigned int offset, unsigned int length);
/* Those words, little endian; NULL outside. */
const uint8_t *sgold_route_words(unsigned int offset, unsigned int length);
/* What the script sends first at every "on" and at "off": everything stopped, the default clocks. */
int sgold_audio_reset(void);
/* Command 29 with the phone's own calibration. */
int sgold_audio_scale(void);
/* The stock's output set-up up to the start, for 16 kHz PCM or the 32 kHz synth. */
int sgold_audio_setup(bool midi);
/* Command 25 with the output clock on (start) or off. */
int sgold_audio_clock(unsigned int pipe, bool on, bool midi);
/* The stock's idle configuration after a stop. */
int sgold_audio_idle(void);
/* Attaches the DSP's request interrupt (once) and enables or disables it. */
int sgold_audio_irq(bool on);

/* Called from the request interrupt while the IMA player isn't running. */
void sgold_midi_request(void);
bool sgold_ima_running(void);
/* From before a recording's first command to after its last. */
bool sgold_mic_running(void);
