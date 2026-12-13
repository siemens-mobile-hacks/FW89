/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* Idle estimate only. Measured S66 thresholds, doc/hw/sgold-s66-power.md. */
static inline uint8_t s66_percent(int mv) {
	static const uint16_t threshold[] = {
	        3550, 3562, 3574, 3586, 3598, 3610, 3622, 3634, 3646, 3664,
	        3676, 3700, 3718, 3736, 3748, 3760, 3772, 3790, 3802, 3826,
	        3844, 3874, 3898, 3934, 3970, 4006, 4042, 4096};
	unsigned int i = 0;
	while (i < sizeof(threshold) / sizeof(threshold[0]) && mv >= threshold[i])
		i++;
	return (uint8_t)(i <= 10 ? i : 10 + (i - 10) * 5);
}
