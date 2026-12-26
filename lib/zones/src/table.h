/* SPDX-License-Identifier: MIT */
/* The table that zones.py writes from the build host's IANA tzdata. */
#pragma once

#include <stdint.h>

struct change {
	uint8_t month, week, wday; /* week 5: the last; wday 0: Sunday */
	int16_t minute;            /* of the local day before the change; may be outside of it */
};

struct zone {
	const char *id;
	int16_t std, summer; /* the same: no summer time */
	struct change start, end;
};

extern const struct zone zones_table[];
extern const unsigned zones_table_count;
