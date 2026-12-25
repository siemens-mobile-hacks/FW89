/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD2 RTC as the stock firmware runs it (doc/hw/rtc.md): one linear 32-bit counter of
 * seconds since 1970-01-01 UTC, counting on the 32 kHz clock through the prescaler and T14, and
 * kept powered by VDD_RTC while the phone is off. The ALARM register carries the stock
 * firmware's marker of whether the time was ever set. Every sequence is the stock's.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The stock firmware waits this long between powering up the 32 kHz oscillator and its clock. */
#define HAL_RTC_OSC_STARTUP_US 700000u
/* FW89's time after the RTC lost power: 2026-12-06 00:00:00 UTC, NuttX's CONFIG_START_*. */
#define HAL_RTC_DEFAULT_TIME 1796515200u

/*
 * First step (stock A04D15DC): module clock, and the 32 kHz oscillator powered up unless it
 * already runs. Returns true if it was started now: then wait HAL_RTC_OSC_STARTUP_US before
 * hal_rtc_clock_enable().
 */
bool hal_rtc_start(void);
/* Second step (stock A04D1698): the 32 kHz clock to the RTC. */
void hal_rtc_clock_enable(void);

enum hal_rtc_state {
	HAL_RTC_OK,       /* running, time set */
	HAL_RTC_NOT_SET,  /* running since a reset to HAL_RTC_DEFAULT_TIME, never set since */
	HAL_RTC_RESTARTED /* was stopped, inconsistent or unpowered: reset to HAL_RTC_DEFAULT_TIME now
	                   */
};

/* Reads the counter. Returns the state, or a negative errno if the RTC can't be accessed. */
int hal_rtc_read(uint32_t *seconds);
/* A running counter and its T14 fraction. Never restart an invalid clock. */
bool hal_rtc_snapshot(uint64_t *us);
/* Sets the counter and marks the time as set. Returns 0 or a negative errno. */
int hal_rtc_write(uint32_t seconds);
/* Marks the time as never set, the counter goes on. Returns 0 or a negative errno. */
int hal_rtc_unset(void);
