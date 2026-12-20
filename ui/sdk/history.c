/* SPDX-License-Identifier: MIT */
/* Adapted from 7cmOS os/linux/power_stats.c. The UI owns the counters for
 * the whole boot. No database, flash writes or separate sampling thread. */
#include "history.h"
#include <string.h>

static unsigned dominant(const struct battery_log *log, unsigned elapsed) {
	for (unsigned i = 0; i < BATTERY_MIXED; i++)
		if ((uint64_t)log->span[i] * 10 >= (uint64_t)elapsed * 9)
			return i;
	return BATTERY_MIXED;
}

static void sample(struct battery_log *log, uint32_t elapsed) {
	struct battery_history *h = &log->data;
	if (!h->count) {
		if (!h->valid)
			return;
		h->count = 1;
	} else {
		uint64_t ms = (uint64_t)log->point_ms + elapsed;
		unsigned steps = ms / 300000;
		log->point_ms = ms % 300000;
		if (steps > BATTERY_POINTS)
			steps = BATTERY_POINTS;
		while (steps--) {
			h->head = (h->head + 1) % BATTERY_POINTS;
			if (h->count < BATTERY_POINTS)
				h->count++;
			h->level[h->head] = BATTERY_GAP;
		}
	}
	h->level[h->head] = h->valid ? h->percent | (h->external ? BATTERY_EXTERNAL : 0) : BATTERY_GAP;
}

void battery_step(struct battery_log *log, uint32_t now, enum battery_activity activity,
        unsigned percent, unsigned mv, bool external) {
	struct battery_history *h = &log->data;
	uint32_t elapsed = now - log->last_ms;
	log->last_ms = now;
	bool valid = percent <= 100 && mv != 0;
	bool continuous = valid && h->valid && !external && !h->external && percent <= h->percent;
	if (!continuous) {
		log->initial = valid ? percent : 0;
		log->discharge_ms = 0;
		log->modes = 0;
		h->remaining_seconds = 0;
		memset(log->span, 0, sizeof(log->span));
	} else {
		log->discharge_ms += elapsed;
		log->span[log->activity] += elapsed;
		unsigned span = 0;
		for (unsigned i = 0; i < BATTERY_MIXED; i++)
			span += log->span[i];
		unsigned drop = h->percent - percent;
		if (span >= 30000 || drop) {
			if (span)
				log->modes |= 1u << dominant(log, span);
			memset(log->span, 0, sizeof(log->span));
			if (drop) {
				unsigned category = BATTERY_MIXED;
				for (unsigned i = 0; i < BATTERY_MIXED; i++)
					if (log->modes == (1u << i))
						category = i;
				h->drain[category] += drop;
				log->modes = 0;
			}
		}
		unsigned total = log->initial - percent;
		h->remaining_seconds = total && log->discharge_ms >= 120000
		                               ? (log->discharge_ms / 1000) * percent / total
		                               : 0;
	}
	log->activity = activity;
	h->valid = valid;
	h->percent = valid ? percent : 0;
	h->mv = mv;
	h->external = external;
	sample(log, elapsed);
}
