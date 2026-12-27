/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "core.h"
#include "sgold_gauge.h"
#include "sgold_low.h"

static uint16_t median(const uint16_t *win) {
	uint16_t v[SGOLD_LOW_WINDOW];
	memcpy(v, win, sizeof(v));
	for (unsigned int i = 1; i < SGOLD_LOW_WINDOW; i++)
		for (unsigned int j = i; j > 0 && v[j] < v[j - 1]; j--) {
			uint16_t t = v[j];
			v[j] = v[j - 1];
			v[j - 1] = t;
		}
	return v[SGOLD_LOW_WINDOW / 2];
}

static bool held(bool cond, bool *on, uint32_t *since, uint32_t now_ms, uint32_t hold_ms) {
	if (!cond)
		return *on = false;
	if (!*on) {
		*on = true;
		*since = now_ms;
	}
	return now_ms - *since >= hold_ms;
}

void sgold_low_add(struct sgold_low *l, int mv, bool loaded, bool supplied, uint32_t now_ms) {
	if (supplied) {
		memset(l, 0, sizeof(*l));
		return;
	}
	if (mv < POLICY_PLAUSIBLE_MV)
		return;
	if (loaded != l->loaded) {
		l->loaded = loaded;
		l->n = l->at = 0;
		l->rest_on = false;
	}
	l->win[l->at] = (uint16_t)mv;
	l->at = (l->at + 1) % SGOLD_LOW_WINDOW;
	if (l->n < SGOLD_LOW_WINDOW && ++l->n < SGOLD_LOW_WINDOW)
		return;
	l->median = median(l->win);
	int pct = sgold_percent(l->median);
	if (pct <= POLICY_LOW_PERCENT)
		l->low = true;
	else if (pct >= SGOLD_LOW_CLEAR_PCT)
		l->low = false;
	bool rest = held(!loaded && l->median <= SGOLD_CUTOFF_MV, &l->rest_on, &l->rest_ms, now_ms,
	        GAUGE_EMPTY_HOLD_MS);
	bool floor = held(
	        l->median <= SGOLD_FLOOR_MV, &l->floor_on, &l->floor_ms, now_ms, GAUGE_FLOOR_HOLD_MS);
	if (rest || floor)
		l->empty = true;
}

int sgold_low_level(const struct sgold_low *l) {
	return l->low ? POLICY_LOW_PERCENT : POLICY_LOW_PERCENT + 1;
}
