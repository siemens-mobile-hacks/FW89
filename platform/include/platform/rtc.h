/* SPDX-License-Identifier: MIT */
/*
 * The real-time clock behind CLOCK_REALTIME (doc/hw/rtc.md). The OS reads it once at start and
 * writes it on every clock_settime(); everyone else uses the C library's time functions.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum rtc_state {
	RTC_STATE_NONE = -1, /* not started, or not accessible */
	RTC_STATE_OK,        /* the time survived or was set since */
	RTC_STATE_NOT_SET,   /* running from the default time, never set */
	RTC_STATE_RESET,     /* reset to the default time at this start */
};

/*
 * Starts the clock as the stock firmware does, including the oscillator's start-up wait if it was
 * off (busy, serving the PMIC watchdog: interrupts may be off), and disables an alarm that another
 * firmware left armed or that has fired. Returns 0 or a negative errno.
 */
int rtc_start(void);
/* Whether rtc_start() found the 32 kHz oscillator off (the RTC lost power, or never ran). */
bool rtc_clock_started(void);
/* Whether rtc_start() found the alarm fired: it switched the phone on. */
bool rtc_alarm_started(void);
/* The mark (hal/rtc.h) the run before left, 0 for none; from the first call on it says "awake". */
uint32_t rtc_last_mark(void);
enum rtc_state rtc_state(void);
/* Seconds since 1970-01-01 UTC; the default time with a negative errno if it can't be read. */
int rtc_read(uint32_t *seconds);
int rtc_write(uint32_t seconds);
/* The next rtc_write(), which the OS makes after clock_settime() returned, is a guess: the state is
 * RTC_STATE_NOT_SET until the one after it. */
void rtc_next_is_guess(void);
/* The minutes local time is ahead of UTC, from the settings (0 until the UI read them): for what
 * keeps local time, such as the memory card's file system. */
void rtc_set_zone(int minutes);
int rtc_zone(void);
/* "ok", "not-set", "reset", "none". */
const char *rtc_state_name(enum rtc_state state);
