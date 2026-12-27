/* SPDX-License-Identifier: MIT */
/* The S66 0602 audio path shared by the IMA player and the MIDI synth (doc/hw/sgold-s66-dsp.md). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SGOLD_PIPE_CONTROL 1
#define SGOLD_PIPE_CONFIG 2
#define SGOLD_PIPE_OUTPUT 4

/* One mailbox command to a held DSP (dsp_power_hold()); 0 when the DSP answers with the negated command, -EIO also while it is hung: the next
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

struct rs_ops;
/* A request of the phone's own stock routing script (sgold_call.c): its entry (enum rs_entry) and selectors
 * (enum rs_sgold_selector). wide_mic: the microphone at 16 kHz, where every stock has it at 8. what: for
 * the log, with the result and the PMIC's registers. */
int sgold_route_request(unsigned int entry, uint8_t *sel, bool wide_mic, const char *what);
/* An "on" with nothing but these callbacks. */
int sgold_route_simulate(uint8_t *sel, const struct rs_ops *with, void *ctx);
/* The last command 28 the script sent: the output's level first, then the step's words. */
extern uint16_t sgold_route_level[5];

/* The tone generator's two level words in what the last "on" set up (doc/hw/srt.md fact G1), and a command
 * to a module of that graph, from any thread. */
extern uint16_t sgold_route_generator[2];
int sgold_route_command(const uint16_t *words, size_t n);
bool sgold_call_on(void);

/* The headset (sgold_headset.c): its route for the player or the synth, and for its microphone. */
int sgold_headset_play(bool on, bool midi);
int sgold_headset_record(bool on, bool wide);
int sgold_headset_step(unsigned int step);
void sgold_headset_rings(bool rings);
uint8_t sgold_headset_kind(void); /* the selector WiredAcc */

/* The way to where sgold_audio_output() said, from the DSP's set-up to the amplifier, and its end. */
int sgold_output_open(bool midi);
int sgold_output_close(void);
/* The synth's gain once more, after a command 28 of the script's. */
void sgold_midi_regain(void);
/* The words of a recording's command at 8 kHz, made for 16 (sgold_mic.c). */
void sgold_mic_widen(uint16_t *words);

/* The stop's IDLE, in layer 1's pipe: -EBUSY when layer 1 needs the DSP again (sgold_l1.c). */
int sgold_l1_idle(void);
extern bool sgold_l1_idled; /* IDLE was the last command in its pipe */
/* Nobody but a resting layer 1 holds the DSP. */
bool sgold_dsp_unused(void);
bool sgold_dsp_stopped(void); /* its clock is off */
