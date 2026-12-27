/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* False on a phone whose loudspeaker's wiring no board describes: nothing can be heard there. */
bool sgold_audio_has_speaker(void);

/* After successful dsp_init(). One owner supplies complete
 * 16 kHz mono packets of 20 ms. Writes block when the queue is full.
 * Stop drains queued audio, then closes the mono route. */
enum { SGOLD_IMA_DEPTH = 12 };
int sgold_ima_write(const uint16_t packet[96]);
int sgold_ima_stop(void);
/* Packets the DSP hasn't asked for, and up to max of the last ones out of the queue again. */
unsigned int sgold_ima_queued(void);
unsigned int sgold_ima_take_back(unsigned int max);

/* Since the last start: buffers the DSP asked for and found no packet (audible clicks), and the
 * longest time between its requests (20 ms each). */
struct sgold_ima_stats {
	unsigned int requests, empty, longest_us;
	unsigned int low; /* fewest packets queued at a request, once the queue was full */
};
void sgold_ima_stats(struct sgold_ima_stats *out);

/* The DSP synth's output gain (Q15, 32768 = the stock's level), audiod's volume on the S66
 * speaker, which has no steps. */
int sgold_midi_gain(uint16_t gain_q15);
/* The stock's key click on the PMIC, over whatever plays; no DSP. */
int sgold_key_click(void);
