/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/system/battery.h>

struct battery_log {
	struct battery_history data;
	uint64_t prior_idle, prior_active;
	uint64_t discharge_ms;
	uint32_t point_ms, last_ms, span[BATTERY_MIXED];
	unsigned modes;
	enum battery_activity activity;
	uint8_t initial;
};

void battery_step(struct battery_log *log, uint32_t now, enum battery_activity activity,
        unsigned percent, unsigned mv, bool external);

/* Restore before the first reading. Only cumulative counters and the graph survive. */
bool battery_restore(struct battery_log *log, const char *path, int64_t utc, uint32_t now);
int battery_save(const struct battery_log *log, const char *path, int64_t utc);
