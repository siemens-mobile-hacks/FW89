/* SPDX-License-Identifier: MIT */
/* The decoder's place above or below the UI (services/audiod/src/overload.h), with a UI that always has
 * work and threads above the decoder, as a headset's encoder. */
#include <assert.h>
#include <stdio.h>

#include "overload.h"

#define CHUNK_US 26000u

struct run {
	unsigned int gap_ms, lines, longest_ui_ms; /* the longest the UI had to wait */
	bool known;
};

/* SECONDS of music whose decoding takes NEED % of the CPU while the threads above take ABOVE %. */
static struct run play(unsigned int need, unsigned int above, unsigned int seconds, int ring_us) {
	struct overload o = {0};
	struct run r = {0};
	uint32_t now = 1000000, ui = now;

	while (now < seconds * 1000000u) {
		bool fill = ring_us >= (int)OVERLOAD_LOW_MS * 1000 || o.below;
		/* Below the UI a tenth of the time is left; the output lifts a chunk when the ring gets low. */
		unsigned int left = fill ? (100 - above) / 10 : 100 - above;
		uint32_t took = CHUNK_US * need / left;

		if (fill) {
			if (now - ui > r.longest_ui_ms * 1000)
				r.longest_ui_ms = (now - ui) / 1000;
			if (!o.below && took > CHUNK_US)
				took = CHUNK_US;
			ui = now + took;
		}
		now += took;
		ring_us += (int)CHUNK_US - (int)took;
		if (ring_us < 0) {
			r.gap_ms += (unsigned int)-ring_us / 1000;
			ring_us = 0;
		}
		r.lines += overload_add(&o, now, took, (uint32_t)ring_us / 1000);
	}
	r.known = o.known;
	return r;
}

int main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	/* Behind an AAC encoder it is busy for nine tenths of the time, and keeps up. */
	struct run r = play(40, 55, 60, 200000);
	printf("keeps up: gaps %u ms, %u lines, UI waited %u ms\n", r.gap_ms, r.lines, r.longest_ui_ms);
	assert(!r.gap_ms && !r.lines && r.longest_ui_ms < 3000);

	/* It can't: the UI gets its turns, the music at least half of its time, the log one line. */
	r = play(120, 0, 60, 200000);
	printf("too slow: gaps %u ms, %u lines, UI waited %u ms\n", r.gap_ms, r.lines, r.longest_ui_ms);
	assert(r.known && r.lines == 1 && r.longest_ui_ms < 1000 && r.gap_ms < 40000);
	puts("PASS");
	return 0;
}
