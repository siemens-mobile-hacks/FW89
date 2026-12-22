/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* S66 only, after successful dsp_init(). One owner supplies complete
 * 16 kHz mono packets. Writes block when the bounded queue is full.
 * Stop drains queued audio, then closes the mono route. */
int sgold_ima_write(const uint16_t packet[96]);
int sgold_ima_stop(void);

/* Since the last start: buffers the DSP asked for and found no packet (audible clicks), and the
 * longest time between its requests (20 ms each). */
struct sgold_ima_stats {
	unsigned int requests, empty, longest_us;
};
void sgold_ima_stats(struct sgold_ima_stats *out);

/* The DSP synth's output gain (Q15, 32768 = the stock's level), audiod's volume on the S66
 * speaker, which has no steps. */
int sgold_midi_gain(uint16_t gain_q15);
/* The stock's key click on the PMIC (S66, S65), over whatever plays; no DSP. */
int sgold_key_click(void);
