/* SPDX-License-Identifier: MIT */
/* The clock's sources (clock.c). UI thread. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct telephony_time;

/* The network told the time (TELEPHONY_EVT_TIME): taken while "Automatic time" is on, kept for
   when it is turned on (ui_clock_auto_on). */
void ui_clock_network(const struct telephony_time *t);
void ui_clock_auto_on(void);
/* Tells BUS_TOPIC_TIME that the zone changed, as ui_clock_set() does for the clock. */
void ui_clock_zone_changed(void);
/* From the day of the build to 2099. */
bool ui_clock_plausible(int64_t utc_s);
