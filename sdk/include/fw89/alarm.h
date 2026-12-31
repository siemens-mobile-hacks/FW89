/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_ALARM_MAX_COUNT  10
#define FW89_ALARM_LABEL_SIZE 49 /* bytes, with the NUL */
#define FW89_STRUCT_V_ALARM   1
struct fw89_alarm {
	uint32_t id; /* 0: a new alarm; saving fills it in */
	uint16_t minute_of_day;
	uint8_t days; /* bit 0 Monday .. bit 6 Sunday; 0: once */
	bool enabled;
	char label[FW89_ALARM_LABEL_SIZE];
};

#define FW89_STRUCT_V_ALARM_OPTIONS 1
struct fw89_alarm_options {
	uint8_t volume;         /* 1 .. FW89_VOLUME_MAX */
	uint8_t snooze_minutes; /* 1 .. 60 */
	bool auto_snooze;       /* rings again when nobody answers */
	bool vibrate;
	bool rising_volume;
};

#define FW89_STRUCT_V_NEXT_ALARM 1
struct fw89_next_alarm {
	uint32_t unix_time; /* scheduled firing, including snooze */
};

/* Deletes a nonzero ID and its pending snooze. Return -ENOENT if the ID no longer exists. */
int fw89_alarm_delete(uint32_t id);

/* Copies the next firing time in Unix seconds, including a snooze. Returns -ENOENT if none is
 * scheduled. Uses the same time base as the date formatters. */
int fw89_alarm_get_next(struct fw89_next_alarm *out);

/* Copies the complete volume, snooze, vibration and rising-volume policy in one read. */
void fw89_alarm_get_options(struct fw89_alarm_options *out);

/* Returns total alarms. Writes at most capacity entries in display order. NULL with zero capacity
 * counts them. Iterate only the copied entries. */
int fw89_alarm_list(struct fw89_alarm *out, unsigned capacity);

/* Starts the standard alarm UI immediately. Returns -EAGAIN during startup, -EBUSY if at capacity
 * or -EINVAL for an invalid title. */
int fw89_alarm_ring_now(const char *title);

/* ID 0 creates and receives a stable ID. Existing IDs update one alarm. Retain unrelated snoozes.
 * Return -ENOSPC when full or -ENOENT for a stale ID. Failure leaves the input unchanged. */
int fw89_alarm_save(struct fw89_alarm *alarm);

/* Validates and saves the full options record. A rejected save preserves the current policy. */
int fw89_alarm_set_options(const struct fw89_alarm_options *options);

#ifdef __cplusplus
}
#endif
