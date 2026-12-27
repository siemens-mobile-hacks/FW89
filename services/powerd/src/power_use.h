/* SPDX-License-Identifier: MIT */
/* What a long stretch with one screen state cost (doc/powerd.md, "Power summary"), for both powerds. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/cpu.h>

#ifdef CPU_SCCU_SLEEP
struct power_use_now {
	bool dark, supplied;
	uint8_t percent;
};

/* With each battery sample: lines for say() every hour, and at the screen's or the supply's change after
   ten minutes at least. It wakes nothing. One thread. */
void power_use(const struct power_use_now *u, uint32_t now, void (*say)(const char *line));
#endif
