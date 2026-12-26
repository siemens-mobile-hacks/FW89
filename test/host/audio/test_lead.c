/* SPDX-License-Identifier: MIT */
/* A headset's buffer against lead.h, in simulated time: packets of 8 ms, a link four times as fast
 * as the sound, and stalls of the phone or the radio. */
#include <assert.h>
#include <stdio.h>

#include "lead.h"

#define MS      1000000u
#define PACKET  (8u * MS)
#define ON_LINK (2u * MS)

struct sink {
	uint64_t now, until; /* until: when its buffer is empty */
	unsigned dry;
	uint64_t most;
};

static void packet(struct sink *s, struct lead *l) {
	s->now += ON_LINK;
	if (s->until < s->now) {
		s->dry += s->until != 0;
		s->until = s->now;
	}
	s->until += PACKET;
	if (s->until - s->now > s->most)
		s->most = s->until - s->now;
	s->now += lead_sent(l, s->now, PACKET);
}

static struct sink play(struct lead *l, uint64_t ns, unsigned stall_ms, unsigned every) {
	struct sink s = {.now = 5000000000u};

	lead_start(l, s.now, ns);
	for (unsigned i = 1; i <= 2000; i++) {
		packet(&s, l);
		if (every && i % every == 0)
			s.now += (uint64_t)stall_ms * MS;
	}
	return s;
}

int main(void) {
	struct lead l;
	struct sink s = play(&l, LEAD_NS, 0, 0);
	uint64_t sound = 2000ull * PACKET;

	/* It fills the buffer once and then goes by the clock, neither faster nor slower. */
	assert(!s.dry && !l.gaps && s.most <= LEAD_NS + 2 * PACKET && s.most >= LEAD_NS - PACKET);
	assert(s.now - 5000000000u + LEAD_NS >= sound - PACKET && s.now - 5000000000u <= sound);
	assert(l.low_ms >= 230);

	/* Stalls of 200 ms aren't heard, and the log has what was left. */
	s = play(&l, LEAD_NS, 200, 150);
	assert(!s.dry && !l.gaps && l.low_ms >= 20 && l.low_ms <= 60);
	assert(s.most <= LEAD_NS + 2 * PACKET);

	/* Longer ones are, are counted, and leave a full buffer again. */
	s = play(&l, LEAD_NS, 600, 500);
	assert(s.dry == 3 && l.gaps == 3 && s.most >= LEAD_NS - PACKET);
	assert(s.most <= LEAD_NS + 2 * PACKET);

	/* Without a lead, for a video, even a short stall is heard. */
	s = play(&l, 0, 60, 150);
	assert(s.dry && s.most <= LEAD_FORGET_NS + 2 * PACKET);
	puts("PASS");
	/* The output starts again, 100 ms after it stopped or with the same sound 400 ms after. */
	for (unsigned late = 0; late < 2; late++) {
		s = play(&l, LEAD_NS, 0, 0);
		s.now += (late ? 400u : 100u) * MS;
		lead_again(&l, s.now, LEAD_NS, late);
		for (unsigned i = 0; i < 100; i++)
			packet(&s, &l);
		assert(s.dry == late && l.gaps == late && s.most <= LEAD_NS + 2 * PACKET);
	}
	/* Other sound after a pause isn't a gap. */
	s.now += 400u * MS;
	lead_again(&l, s.now, LEAD_NS, false);
	packet(&s, &l);
	assert(!l.gaps);

	return 0;
}
