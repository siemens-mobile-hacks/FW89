/* SPDX-License-Identifier: MIT */
/* The phone's time zone; its rules are in ui/sdk/zone.h. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct ui_zone {
	int16_t min;    /* the UTC offset now, summer time included (FW89_SYSTEM_SETTING_TIME_ZONE_MINUTES) */
	uint8_t region; /* lib/zones, or 0 */
	bool away;      /* the network says otherwise than the region: min holds */
};
