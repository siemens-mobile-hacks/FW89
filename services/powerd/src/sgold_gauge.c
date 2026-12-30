/* SPDX-License-Identifier: MIT */
#include "sgold_gauge.h"

static const uint16_t s66[SGOLD_LEVELS] = {
        4150, 4096, 4042, 4006, 3970, 3934, 3898, 3874, 3844, 3826, 3802, 3790, 3772, 3760, 3748,
        3736, 3718, 3700, 3676, 3664, 3646, 3634, 3622, 3610, 3598, 3586, 3574, 3562, 3550};
static const uint16_t *levels = s66;

void sgold_gauge_use(const uint16_t *level_mv) {
	levels = level_mv ? level_mv : s66;
}

/* The last voltage above the reading counts, as in the stock: the ME75's don't all fall. */
uint8_t sgold_percent(int mv) {
	uint8_t percent = 100;
	for (unsigned int i = 0; i < SGOLD_LEVELS; i++)
		if (mv < levels[i])
			percent = (uint8_t)(i <= 18 ? 100 - 5 * i : 28 - i);
	return percent;
}

/* A small wobble across a boundary keeps the previous level. */
#define HYSTERESIS_MV 6
#define MAX_SAG_MV    60
#define LOW_INDEX     18 /* below this voltage the stock table gives 10 % or less */

uint8_t sgold_discharge_percent(struct sgold_discharge *d, int mv, int median, bool loaded) {
	if (!d->valid) {
		d->percent = sgold_percent(mv);
		d->valid = true;
	}
	if (!median)
		return d->percent;

	if (!loaded) {
		d->rest_mv = (uint16_t)median;
		d->sag_mv = 0;
	} else if (!d->loaded && d->rest_mv > median) {
		/* Learn only at the load edge. A further fall under the same load is discharge. */
		int drop = d->rest_mv - median;
		d->sag_mv = (uint16_t)(drop > MAX_SAG_MV ? MAX_SAG_MV : drop);
	}
	d->loaded = loaded;
	/* Fade the correction out near the low alert. A load easing cannot top the last rest. */
	int estimate = median;
	int margin = median - levels[LOW_INDEX];
	if (d->sag_mv && margin > 0) {
		estimate += d->sag_mv < margin / 2 ? d->sag_mv : margin / 2;
		if (estimate > d->rest_mv)
			estimate = d->rest_mv;
	}
	int lower = sgold_percent(estimate - HYSTERESIS_MV);
	int upper = sgold_percent(estimate + HYSTERESIS_MV);
	if (d->percent < lower)
		d->percent = (uint8_t)lower;
	if (d->percent > upper)
		d->percent = (uint8_t)upper;
	return d->percent;
}
