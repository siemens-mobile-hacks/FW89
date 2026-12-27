/* SPDX-License-Identifier: MIT */
/* The log line of what the phone's own outputs played, the same on every DSP. */
#pragma once

#include <stdint.h>

#include "player.h"

struct local_report {
	const char *path;  /* "direct", "live" or "queue" */
	uint32_t played_ms;
	uint32_t gaps;     /* blocks the DSP found missing */
	uint32_t gap_ms;
	uint32_t low_ms;   /* the output queue's lowest level, UINT32_MAX: unknown */
	unsigned int cpu;  /* percent */
};

void report_local(const struct player_levels *lv, const struct local_report *r);
/* The busiest threads since the last call. */
void report_threads(void);
/* "-" for UINT32_MAX. */
void report_ms(char *s, size_t size, uint32_t ms);
