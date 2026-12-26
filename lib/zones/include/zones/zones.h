/* SPDX-License-Identifier: MIT */
/*
 * The time zones by region, with their summer time (doc/ui/README.md, "Date and time"). A region is
 * a number from 1 on, as the settings keep it; 0 is none. Times are minutes since 1970 in UTC,
 * offsets minutes east of UTC. The rules are today's: for a year in the past they can be wrong.
 */
#pragma once

#include <stdint.h>

#define ZONES_NEVER INT64_MAX

unsigned zones_count(void);
/* "berlin", the name in the strings' [world]; NULL for no region. */
const char *zones_id(unsigned region);
/* The offset at that time, summer time included; 0 for no region. */
int zones_offset(unsigned region, int64_t utc_min);
/* The first change of the offset after that time, or ZONES_NEVER. */
int64_t zones_next(unsigned region, int64_t utc_min);
/* The regions from west to east: the nth (from 0), or 0. */
unsigned zones_eastward(unsigned n);
