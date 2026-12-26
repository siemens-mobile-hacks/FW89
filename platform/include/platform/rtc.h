/* SPDX-License-Identifier: MIT */
/*
 * The real-time clock behind CLOCK_REALTIME (doc/hw/rtc.md). The OS reads it once at start and
 * writes it on every clock_settime(); everyone else uses the C library's time functions.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

enum rtc_state {
	RTC_STATE_NONE = -1, /* not started, or not accessible */
	RTC_STATE_OK,        /* the time survived or was set since */
	RTC_STATE_NOT_SET,   /* running from the default time, never set */
	RTC_STATE_RESET,     /* reset to the default time at this start */
};

/*
 * Starts the clock as the stock firmware does, including the oscillator's start-up wait if it was
 * off (busy, serving the PMIC watchdog: interrupts may be off), and disables an alarm that has
 * fired or is past. One still to come stays armed until rtc_alarm_arm() or rtc_alarm_disarm(), so
 * that a start that is cut short doesn't lose it. Returns 0 or a negative errno.
 */
int rtc_start(void);
/* Whether rtc_start() found the 32 kHz oscillator off (the RTC lost power, or never ran). */
bool rtc_clock_started(void);
/* Whether rtc_start() found the alarm fired: it switched the phone on, or fired during a restart.
   For which time, in seconds of the clock: 0 when it didn't. */
bool rtc_alarm_started(void);
uint32_t rtc_alarm_started_at(void);
/*
 * The alarm that starts the phone (doc/hw/rtc.md, facts 25-27), in seconds since 1970-01-01 UTC, in
 * place of any other. While the time was never set the RTC takes none: -EAGAIN, and it is armed
 * when the time is set. It is armed again after each change of the time too.
 */
int rtc_alarm_arm(uint32_t seconds);
int rtc_alarm_disarm(void);
/* The last step before the phone goes off. The RTC compares for equality only: an alarm that is due
   just now, or was during the switch-off, would never fire, so it is moved on by a few seconds. */
void rtc_alarm_going_off(void);
/* The time zone that the stock firmware was set to (doc/hw/alarm-stock.md, fact 22): its region's
   number and the shift set by hand. 0, or -errno. */
int rtc_stock_zone(uint8_t *region, int8_t *quarters);
/* The mark (hal/rtc.h) the run before left, 0 for none; from the first call on it says "awake". */
uint32_t rtc_last_mark(void);
enum rtc_state rtc_state(void);
/* Seconds since 1970-01-01 UTC; the default time with a negative errno if it can't be read. */
int rtc_read(uint32_t *seconds);
int rtc_write(uint32_t seconds);
/* The next rtc_write(), which the OS makes after clock_settime() returned, is a guess: the state is
 * RTC_STATE_NOT_SET until the one after it. */
void rtc_next_is_guess(void);
/*
 * Local time, by the UI's time zone: UTC until it gave one. Each time gets the offset of its own day,
 * summer time included, as it is shown: a file of January has the same time in July. In minutes since
 * 1970; called on any thread.
 */
struct rtc_zone {
	int64_t (*local)(int64_t utc);
	int64_t (*utc)(int64_t local);
};
void rtc_set_zone(const struct rtc_zone *zone);
/* In seconds since 1970. */
time_t rtc_local(time_t utc);
time_t rtc_utc(time_t local);
/* "ok", "not-set", "reset", "none". */
const char *rtc_state_name(enum rtc_state state);
