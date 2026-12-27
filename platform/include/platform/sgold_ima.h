/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/audio_route.h>

/* False on a phone whose loudspeaker's wiring no board describes: nothing can be heard there. */
bool sgold_audio_has_speaker(void);
/* The loudspeaker's volume steps, the stock's: the amplifier's code at each, 1.5 dB of attenuation a
 * code, the loudest last. Their number, 0 without a speaker. */
unsigned int sgold_audio_steps(const uint8_t **gain);
/* Takes step 0 (the quietest) to the last of the output's, for the next start or what plays. 0 or -EIO. */
int sgold_audio_step(unsigned int step);

/* The same of the wired headset, by the phone's stock routing script; 0 without one. */
unsigned int sgold_headset_steps(const uint8_t **gain);
/* Where the next start plays (AUDIO_SPEAKER, AUDIO_HEADSET), and whether it rings: the headset's sound then
 * fades in, as the stocks protect the ear. */
void sgold_audio_output(enum audio_output output, bool rings);

/* After successful dsp_init(). One owner supplies complete
 * 16 kHz mono packets of 20 ms. Writes block when the queue is full.
 * Stop drains queued audio, then closes the mono route. */
enum { SGOLD_IMA_DEPTH = 12, SGOLD_IMA_LIVE = 4 };
/* The most packets queued from the next start on: SGOLD_IMA_LIVE to SGOLD_IMA_DEPTH. */
void sgold_ima_depth(unsigned int depth);
int sgold_ima_write(const uint16_t packet[96]);
int sgold_ima_stop(void);
/* Packets the DSP hasn't asked for, and up to max of the last ones out of the queue again. */
unsigned int sgold_ima_queued(void);
unsigned int sgold_ima_take_back(unsigned int max);

/* Since the last start: buffers the DSP asked for and found no packet (audible clicks), and the
 * longest time between its requests (20 ms each). */
struct sgold_ima_stats {
	unsigned int requests, empty, longest_us;
	unsigned int low; /* fewest packets queued at a request, once the queue was full; UINT_MAX: none */
};
void sgold_ima_stats(struct sgold_ima_stats *out);
void sgold_ima_low_reset(void);

/* The DSP synth's output gain (Q15, 32768 = the stock's level): what audiod's volume leaves between
 * and below the speaker's steps. */
int sgold_midi_gain(uint16_t gain_q15);
/* The stock's key click on the PMIC, over whatever plays; no DSP. */
int sgold_key_click(void);
