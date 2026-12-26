/* SPDX-License-Identifier: MIT */
/*
 * A fake RTC for hal/src/rtc/rtc.c whose registers outlive a restart, as they do while the
 * battery is in, with the host's stand-ins for the HAL's IRQ, time and watchdog calls.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The RTC's domain powered up from nothing: the module's reset values. */
void fake_rtc_power_on_reset(void);
/* Phone off with the battery in: the counter runs on if the RTC was left running, and an alarm it passes
   is requested. */
void fake_rtc_switched_off(uint32_t seconds);
/* The alarm's request or the RTC's interrupt is up. */
bool fake_rtc_request(void);
/* The supply dropped with the registers kept: RTCBAD set. */
void fake_rtc_supply_drop(void);
void fake_rtc_half_second(void);
/* An earlier firmware left the oscillator on and the counter stopped. */
void fake_rtc_counter_stopped(void);
/* A new start: the interface is off and the counts below start again. */
void fake_rtc_restart(void);

/* The oscillator on with its clock, RTCBAD clear. */
bool fake_rtc_clock_on(void);
bool fake_rtc_rtcbad(void);
/* CON RUN and PRE with T14's one-second reload. */
bool fake_rtc_counting(void);
/* SCU_RTCIF and CLK_SEL off again, and at least one access since the restart closed that way. */
bool fake_rtc_closed(void);
uint32_t fake_rtc_alarm(void);
/* ALARM alone written, as by another firmware or a mark: nothing is armed by it. */
void fake_rtc_alarm_left(uint32_t value);
/* CNT writes since the restart. */
unsigned fake_rtc_cnt_writes(void);
/* Time from PU32K alone to CLK32KEN since the restart; -1 if the oscillator wasn't started. */
int64_t fake_rtc_osc_wait_us(void);
