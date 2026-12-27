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
