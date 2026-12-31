/* SPDX-License-Identifier: MIT */
/*
 * Appointments and birthdays between their file (reminder.c) and the alarms, whose clock, RTC alarm
 * and dialog they share (alarm.c). Times are UTC, in minutes unless a name says seconds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- reminder.c, for alarm.c --------------------------------------------------------------- */

/* The first one after that minute, or -1. */
int64_t ui_reminder_first(int64_t after);
/* Those after the one minute and up to the other are due, or missed if they were up to `missed`: of one
   that repeats, the last. True if there was any. */
bool ui_reminder_take(int64_t after, int64_t at, int64_t missed);
/* The clock was set by so many seconds: a snoozed one keeps its distance. */
void ui_reminder_moved(int64_t seconds);
/* When a snoozed one comes back, in seconds; -1 for none. */
int64_t ui_reminder_snoozed(void);
/* As ui_reminder_first(), or a snoozed one that comes back earlier. */
int64_t ui_reminder_next(int64_t after);
/* The day of an appointment as text, "Today" for the present one, and its time: -1 for none. */
void ui_reminder_when(char *buf, size_t len, int32_t day, int minute);
/* One waits to be shown now. */
bool ui_reminder_waits(void);
/* Shows the next one, unless something else is due first (free: no alarm rings or asks). */
uint32_t ui_reminder_tick(bool free, bool in_call);
/* An alarm takes the dialog: it comes back afterwards. A call: it is snoozed. */
void ui_reminder_hide(bool call);

/* --- alarm.c, for reminder.c --------------------------------------------------------------- */

int64_t ui_alarm_now(void); /* seconds */
/* There are new appointments, perhaps with a time that is past. */
void ui_alarm_told_new(void);
bool ui_alarm_reduced(void);
/* The dialog opens, in a phone that isn't on too; and the last one was answered. */
void ui_alarm_show(void);
void ui_alarm_close(void);
