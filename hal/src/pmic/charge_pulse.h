/* SPDX-License-Identifier: MIT */
/*
 * The pulse generator behind hal_charge_pulse(), one step per charging tick. Pure: the driver's
 * interrupt, the host tests and tools/re/charge_compare.py run the same code.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct charge_pulse {
	bool on;
	bool level;
	uint16_t on_ticks, off_ticks;
	uint32_t left;

	bool off_first;       /* every call starts the pulses again with their off phase */
	uint16_t rest, every; /* once in every ticks an off phase shorter than rest is rest long */
	bool restart, stretch;
	uint16_t since;
};

/* New times; returns the level to drive now. */
static inline bool charge_pulse_set(struct charge_pulse *p, unsigned on, unsigned off) {
	bool fresh = !p->on || on != p->on_ticks;
	p->on = true;
	p->on_ticks = (uint16_t)on;
	p->off_ticks = (uint16_t)off;
	if (p->off_first) {
		p->restart = off != 0;
		p->left = on;
		if (off == 0)
			p->level = true;
	} else if (fresh) {
		p->left = on;
		p->level = true;
	}
	return p->level;
}

/* One tick; true when the level changed. */
static inline bool charge_pulse_tick(struct charge_pulse *p) {
	if (!p->on)
		return false;
	bool was = p->level;
	if (p->every && p->off_ticks && p->off_ticks <= p->rest && ++p->since >= p->every) {
		p->since = 0;
		p->stretch = true;
	}
	if (p->restart) {
		p->restart = false;
		p->level = false;
		p->left = p->off_ticks;
	} else if (--p->left == 0) {
		p->level = !(p->level && p->off_ticks);
		p->left = p->level ? p->on_ticks : p->off_ticks;
	}
	if (p->stretch && !p->level && p->left == 1) {
		p->stretch = false;
		if (p->off_ticks < p->rest)
			p->left += p->rest - p->off_ticks;
	}
	return p->level != was;
}
