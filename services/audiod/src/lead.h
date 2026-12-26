/* SPDX-License-Identifier: MIT */
/* How far ahead of its playing a headset gets its sound. Its own buffer then covers a stall of the
 * radio or of this phone. Pure arithmetic in ns, tested on the host. */
#ifndef AUDIOD_LEAD_H
#define AUDIOD_LEAD_H

#include <stdbool.h>
#include <stdint.h>

#define LEAD_NS        250000000u
#define LEAD_FORGET_NS 100000000u /* without a lead */

struct lead {
	uint64_t ns, next; /* next: when the next sound is to be sent */
	bool filled;
	uint32_t gaps, low_ms; /* for the log; low_ms UINT32_MAX: not known */
};

/* ns 0: no lead, for a video, whose pictures go by the sound's clock. */
static inline void lead_start(struct lead *l, uint64_t now, uint64_t ns) {
	*l = (struct lead){.ns = ns, .next = now - ns, .low_ms = UINT32_MAX};
}

/* The output starts again. While the headset still plays what it was sent, or if the same sound GOES
 * ON, the lead does too: a new one would overfill the headset's buffer, and hide a gap. */
static inline void lead_again(struct lead *l, uint64_t now, uint64_t ns, bool goes_on) {
	if (!ns || l->ns != ns || !l->filled || (!goes_on && now > l->next + ns)) {
		lead_start(l, now, ns);
		return;
	}
	l->gaps = 0;
	l->low_ms = UINT32_MAX;
}

/* When the headset has played all that was sent. */
static inline uint64_t lead_until(const struct lead *l) {
	return l->next + l->ns;
}

/* Sound of LENGTH has been sent at NOW: how long to wait before the next. */
static inline uint64_t lead_sent(struct lead *l, uint64_t now, uint64_t length) {
	if (now > l->next + (l->ns ? l->ns : LEAD_FORGET_NS)) {
		/* The headset has run dry: it plays on from here, so the lead starts over. */
		l->next = now - l->ns;
		l->gaps += l->filled || !l->ns;
		l->filled = false;
	} else if (l->filled) {
		uint32_t ms = (uint32_t)((l->ns + l->next - now) / 1000000);

		if (ms < l->low_ms)
			l->low_ms = ms;
	}
	l->next += length;
	if (l->next <= now)
		return 0;
	l->filled = l->ns != 0;
	return l->next - now;
}

#endif
