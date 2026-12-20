/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Internal to Settings and the UI. A share of observed percentage drops,
 * not a measurement of current used by each component. */
enum battery_activity {
	BATTERY_SCREEN,
	BATTERY_CALL,
	BATTERY_AUDIO,
	BATTERY_BACKGROUND,
	BATTERY_MIXED,
	BATTERY_ACTIVITIES
};
/* One sample per five minutes plus the current endpoint. High bit means
 * external power. 0xff marks an interval without a reading. */
enum {
	BATTERY_POINTS = 24 * 12 + 1,
	BATTERY_EXTERNAL = 128,
	BATTERY_GAP = 255
};
struct battery_history {
	uint8_t level[BATTERY_POINTS];
	uint16_t head, count;
	uint64_t idle_seconds, active_seconds, remaining_seconds;
	uint32_t drain[BATTERY_ACTIVITIES];
	bool valid, external;
	uint8_t percent;
	uint16_t mv;
};

/* UI thread only. The snapshot is borrowed until the next UI tick. */
const struct battery_history *fw89_battery_history(void);
