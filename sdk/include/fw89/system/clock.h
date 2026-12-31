/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/clock.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sets the phone's clock. */
int fw89_clock_set(const struct fw89_date_time *date_time);

/* Result of that. */
int fw89_clock_sync_result(void);

/* Sets the clock from an internet time server. */
int fw89_clock_sync_start(void);

/* Lists the time zone regions. */
unsigned fw89_time_region_at(unsigned index);

/* A region's largest city. */
const char *fw89_time_region_city(unsigned region);

/* A region's current offset from UTC. */
int fw89_time_region_offset_minutes(unsigned region);

/* Save space in a notice by omitting the current year. */
int fw89_format_message_time(uint32_t when, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
