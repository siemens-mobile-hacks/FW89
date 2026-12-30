/* SPDX-License-Identifier: MIT */
#pragma once

#include <hal/charge_tick.h>
#include <platform/power.h>

static inline unsigned int drain_tick_samples(struct power_tick_sample *out, unsigned int max,
        unsigned int *lost, int (*millivolts)(const struct hal_charge_sample *)) {
	struct hal_charge_sample raw[8];
	unsigned int n = 0;
	if (lost)
		*lost = 0;
	while (n < max) {
		unsigned int want = max - n < 8 ? max - n : 8, l = 0;
		unsigned int got = hal_charge_tick_samples(raw, want, &l);
		if (lost)
			*lost += l;
		for (unsigned int i = 0; i < got; i++, n++) {
			out[n] = (struct power_tick_sample){.tick = raw[i].tick,
			        .mv = raw[i].err < 0 ? -1 : millivolts(&raw[i]),
			        .pulse = raw[i].level,
			        .burst = raw[i].burst,
			        .since_off = raw[i].since_off};
		}
		if (got < want)
			break;
	}
	return n;
}
