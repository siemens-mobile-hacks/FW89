/* SPDX-License-Identifier: MIT */
/* The decoder's place above or below the UI (services/audiod/src/overload.h): a CPU shared out by the
 * millisecond between threads above the decoder, the decoder and a UI that is busy for BUSY_MS of
 * every EVERY_MS. */
#include <assert.h>
#include <stdio.h>

#include "overload.h"

#define CHUNK_US 26000u
#define RING_US  2000000
#define FILL_US  300000 /* player.c's FILL_MS */

struct run {
	unsigned int gap_ms, lines, longest_ui_ms; /* the longest the UI had to wait */
	bool known;
};

/* SECONDS of music whose decoding takes NEED % of the CPU while the threads above take ABOVE %. */
static struct run play(unsigned int need, unsigned int above, unsigned int seconds,
        unsigned int busy_ms, unsigned int every_ms) {
	struct overload o = {0};
	struct run r = {0};
	int ring = 200000, left = 0;
	unsigned int ui_waits = 0;
	uint32_t t0 = 0;
	bool began_below = false, below = false, fill = false;

	for (uint32_t ms = 1; ms < seconds * 1000; ms++) {
		uint32_t now = ms * 1000;
		bool ui = ms % every_ms < busy_ms;

		if (!left && ring + (int)CHUNK_US <= RING_US) {
			left = (int)(CHUNK_US * need / 100);
			t0 = now;
			fill = ring >= FILL_US;
			below = began_below = fill || o.below;
		}
		/* The output looks once a granule. */
		if (left && below && ms % 26 == 0 && overload_lift(fill, t0, now, ring < FILL_US))
			below = false;
		bool runs = left && !(below && ui);

		ui_waits = ui && runs && above + need >= 100 ? ui_waits + 1 : 0;
		if (ui_waits > r.longest_ui_ms)
			r.longest_ui_ms = ui_waits;
		if (runs && (left -= (int)(1000 - above * 10)) <= 0) {
			left = 0;
			ring += (int)CHUNK_US;
			r.lines += overload_add(&o, now, began_below ? 0 : now - t0, (uint32_t)ring / 1000, 0);
		}
		ring -= 1000;
		if (ring < 0) {
			ring = 0;
			r.gap_ms++;
		}
	}
	r.known = o.known;
	return r;
}

/* The radio stands still for STOP_MS, and the headset runs dry. Then an encoder above the decoder that
 * takes ENCODE % of the CPU fills the headset's LEAD_US again, from the ring. A program between the
 * decoder and its place below the UI wants all that is left, as one that writes flash does. Returns the
 * ms after the stop from which on the sound has gaps no more. */
static unsigned int after_a_stop(unsigned int decode, unsigned int encode, unsigned int stop_ms) {
	enum { LEAD_US = 250000, SECONDS = 20, BLOCK_US = 12000 };
	struct overload o = {0};
	int ring = FILL_US, lead = 0, dec = 0, enc = 0;
	unsigned int last = 0;
	uint32_t t0 = 0;
	bool began_below = false, below = false, fill = false;

	for (uint32_t ms = 1; ms < SECONDS * 1000; ms++) {
		uint32_t now = ms * 1000;
		bool stopped = ms <= stop_ms;

		if (!stopped && !enc && lead < LEAD_US && ring >= BLOCK_US) {
			ring -= BLOCK_US;
			enc = (int)(BLOCK_US * encode / 100);
		}
		uint32_t ahead_ms = (uint32_t)lead / 1000, ready_ms = (uint32_t)ring / 1000 + ahead_ms;
		bool enough = overload_fill((uint32_t)ring / 1000, ahead_ms, FILL_US / 1000, true);

		if (!dec) {
			dec = (int)(CHUNK_US * decode / 100);
			t0 = now;
			fill = enough;
			below = began_below = fill || (o.below && !overload_end(&o, ready_ms));
		}
		if (below && ms % 12 == 0 &&
		        ((!fill && overload_end(&o, ready_ms)) || overload_lift(fill, t0, now, !enough)))
			below = false;
		if (enc) {
			if ((enc -= 1000) <= 0) {
				enc = 0;
				lead += BLOCK_US;
			}
		} else if (!below && (dec -= 1000) <= 0) {
			dec = 0;
			ring += (int)CHUNK_US;
			overload_add(&o, now, began_below ? 0 : now - t0, (uint32_t)ring / 1000,
			        (uint32_t)lead / 1000);
		}
		if ((lead -= 1000) < 0) {
			lead = 0;
			last = stopped ? 0 : ms - stop_ms;
		}
	}
	return last;
}

int main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);

	/* A list that takes 3.5 s to open, for a headset's encoder above the decoder and without. */
	struct run r = play(40, 45, 60, 3500, 8000);
	printf("SBC, UI busy for 3.5 s: gaps %u ms, %u lines\n", r.gap_ms, r.lines);
	assert(!r.gap_ms && !r.lines);

	/* Behind an AAC encoder it is busy for nine tenths of the time, and keeps up. */
	r = play(40, 55, 60, 1000, 1000);
	printf("AAC, UI always busy: gaps %u ms, %u lines\n", r.gap_ms, r.lines);
	assert(!r.gap_ms && !r.lines);

	/* It can't: the UI gets its turns, the music at least half of its time, the log one line. */
	r = play(120, 0, 60, 1000, 1000);
	printf("too slow: gaps %u ms, %u lines, UI waited %u ms\n", r.gap_ms, r.lines, r.longest_ui_ms);
	assert(r.known && r.lines == 1 && r.longest_ui_ms < 1100 && r.gap_ms < 40000);

	/* MP3 behind the AAC encoder while a flash write slows both and a program takes the rest. */
	unsigned int ms = after_a_stop(20, 62, 0);
	printf("AAC after a stop of the radio: gaps for %u ms\n", ms);
	assert(ms < 500);

	/* Three seconds of standing still are time to decode what the headset then takes at once. */
	for (unsigned int decode = 26; decode <= 30; decode += 2) {
		ms = after_a_stop(decode, 60, 3000);
		printf("%u %% of the CPU after 3 s without the radio: gaps for %u ms\n", decode + 60, ms);
		assert(ms < 50);
	}
	puts("PASS");
	return 0;
}
