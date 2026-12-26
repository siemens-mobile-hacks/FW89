/* SPDX-License-Identifier: MIT */
/*
 * The phone's time zone (doc/ui/README.md, "Time zone"): a region with its summer time, or a plain
 * offset. The network's word counts more than the region's rules: where it says something else, its
 * offset holds and the region waits until the network agrees with it again. An offset from the
 * network has summer time in it already, so the region's is never added to it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zones/zones.h>

#include "ui/zone.h"

#define ZONE_DAY 1440
/* A network may move its offset hours before or after the change. */
#define ZONE_GRACE ZONE_DAY

static inline bool zone_by_region(const struct ui_zone *z) {
	return z->region && !z->away;
}

static inline int zone_offset(const struct ui_zone *z, int64_t utc_min) {
	return zone_by_region(z) ? zones_offset(z->region, utc_min) : z->min;
}

/* Whether the region has that offset now, or had or will have it within ZONE_GRACE of a change. */
static inline bool zone_agrees(unsigned region, int min, int64_t utc_min) {
	if (zones_offset(region, utc_min) == min)
		return true;
	int64_t change = zones_next(region, utc_min - ZONE_GRACE);
	return change <= utc_min + ZONE_GRACE &&
	       (zones_offset(region, change - 1) == min || zones_offset(region, change) == min);
}

/* The network told an offset at that time. */
static inline void zone_network(struct ui_zone *z, int min, int64_t utc_min) {
	z->away = z->region && !zone_agrees(z->region, min, utc_min);
	z->min = (int16_t)(zone_by_region(z) ? zones_offset(z->region, utc_min) : min);
}

/* min follows the region's changes; whether it moved. */
static inline bool zone_follow(struct ui_zone *z, int64_t utc_min) {
	int min = zone_offset(z, utc_min);
	bool moved = min != z->min;
	z->min = (int16_t)min;
	return moved;
}
