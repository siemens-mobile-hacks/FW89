/* SPDX-License-Identifier: MIT */
/* When the decoder has to make room for the UI. Pure arithmetic in us, tested on the host. */
#ifndef AUDIOD_OVERLOAD_H
#define AUDIOD_OVERLOAD_H

#include <stdbool.h>
#include <stdint.h>

#define OVERLOAD_WINDOW_US 500000u
#define OVERLOAD_PCT       75u
#define OVERLOAD_WINDOWS   2u
#define OVERLOAD_LOW_MS    200u /* below 300, where a UI that is busy holds a decoder that keeps up */
#define OVERLOAD_GAIN_MS   30u  /* of sound a window: enough to get there within seconds */

struct overload {
	uint32_t t0, busy, ready_ms;
	unsigned int slow; /* windows without a gain, in a row */
	bool below; /* this window decodes below the UI */
	bool known; /* the log has it */
};

/*
 * A decoder busy for most of a window can't keep up with real time (a slow CPU clock, an encoder
 * for a headset above it): decoding above the UI would starve it for good, and its watchdog
 * switches the phone off. So after OVERLOAD_PCT of two windows with little sound ready and none
 * gained, one window decodes below the UI, and then every second one until there is a gain. One that gains keeps up, however busy: the time
 * includes the threads above it, of which a headset's AAC encoder takes half the CPU. The gain is of
 * all the sound ahead: after a stall the output's queue and the headset's buffer fill before the ring.
 * The window after that never does: below the UI a chunk takes as long as the UI likes, which says
 * nothing about the decoder and would keep it there for as long as the UI has work.
 * Called after each chunk of BUSY us above the UI, or 0 for one that began below it, with RING_MS
 * of sound ready and AHEAD_MS more that the output has. Returns whether the log has something new: known.
 */
static inline bool overload_add(struct overload *o, uint32_t now, uint32_t busy, uint32_t ring_ms,
        uint32_t ahead_ms) {
	uint32_t ready_ms = ring_ms + ahead_ms;

	if (!o->t0) {
		o->t0 = now;
		o->ready_ms = ready_ms;
	}
	o->busy += busy;
	uint32_t span = now - o->t0;
	if (span < OVERLOAD_WINDOW_US)
		return false;
	bool was_below = o->below, known = o->known;

	if (!was_below) {
		bool slow = ring_ms < OVERLOAD_LOW_MS && ready_ms < o->ready_ms + OVERLOAD_GAIN_MS &&
		            (uint64_t)o->busy * 100 > (uint64_t)span * OVERLOAD_PCT;
		o->slow = slow ? o->slow + 1 : 0;
	}
	o->below = !was_below && o->slow >= OVERLOAD_WINDOWS;
	o->known = o->below || (was_below && known);
	o->t0 = now;
	o->busy = 0;
	o->ready_ms = ready_ms;
	return o->known != known;
}

/* Whether to lift a chunk that began below the UI at T0: a background fill (FILL) when the sound
 * runs low, one that made room when its window is over, although the UI let it finish nothing. */
static inline bool overload_lift(bool fill, uint32_t t0, uint32_t now, bool low) {
	return fill ? low : now - t0 >= OVERLOAD_WINDOW_US;
}

#endif
