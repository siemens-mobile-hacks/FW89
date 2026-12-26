/* SPDX-License-Identifier: MIT */
/*
 * The RTC across restarts (doc/hw/rtc.md): hal/src/rtc/rtc.c and platform/rtc/rtc_time.c on
 * fake/fake_rtc.c, whose registers survive a restart as they do while the battery is in. A time
 * that was set comes back at the next start without a CNT write or the oscillator's wait; a
 * power loss and an RTCBAD (supply drop) reset the counter once and clear RTCBAD, so the start
 * after that finds the clock running. Built for the PMB8875 (SGOLD) and the PMB8876 (SGOLD2).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/rtc.h>
#include <platform/rtc.h>

#include "../lib/check.h"
#include "fake/fake_rtc.h"

#define SET_TIME 1900000000u
#define OFF_FOR  3600u

static void start(void) {
	fake_rtc_restart();
	CHECK_INT(rtc_start(), 0);
	CHECK(fake_rtc_closed());
	CHECK(fake_rtc_clock_on());
	CHECK(fake_rtc_counting());
	if (rtc_clock_started())
		CHECK(fake_rtc_osc_wait_us() >= HAL_RTC_OSC_STARTUP_US);
	else
		CHECK_INT(fake_rtc_osc_wait_us(), -1);
}

static uint32_t now(void) {
	uint32_t seconds = 0;

	CHECK_INT(rtc_read(&seconds), 0);
	return seconds;
}

static void test_time_survives(void) {
	fake_rtc_power_on_reset();
	start();
	CHECK(rtc_clock_started());
	CHECK_INT(rtc_state(), RTC_STATE_RESET);
	CHECK_INT(now(), HAL_RTC_DEFAULT_TIME);
	CHECK_INT(fake_rtc_alarm(), 0xffffadad);

	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(rtc_state(), RTC_STATE_OK);
	CHECK_INT(now(), SET_TIME);
	CHECK_INT(fake_rtc_alarm(), 0xffffad00);

	for (unsigned i = 1; i <= 2; i++) {
		fake_rtc_switched_off(OFF_FOR);
		start();
		CHECK(!rtc_clock_started());
		CHECK_INT(rtc_state(), RTC_STATE_OK);
		CHECK_INT(fake_rtc_cnt_writes(), 0);
		CHECK_INT(now(), SET_TIME + i * OFF_FOR);
	}
}

static void test_never_set(void) {
	fake_rtc_power_on_reset();
	start();
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK(!rtc_clock_started());
	CHECK_INT(rtc_state(), RTC_STATE_NOT_SET);
	CHECK_INT(fake_rtc_cnt_writes(), 0);
	CHECK_INT(now(), HAL_RTC_DEFAULT_TIME + OFF_FOR);
}

/* The mark outlives a turn-off, leaves the time alone and gives way to the stock's markers. */
static void test_mark(void) {
	const uint32_t asleep = HAL_RTC_MARK(HAL_RTC_MARK_ASLEEP, 95, 3);
	uint32_t at;

	fake_rtc_power_on_reset();
	start();
	hal_rtc_mark_set(asleep);
	CHECK_INT(fake_rtc_alarm(), 0xffffadad); /* never set stays so */
	CHECK_INT(hal_rtc_mark_get(), 0);

	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(hal_rtc_mark_get(), 0);
	hal_rtc_mark_set(asleep);
	fake_rtc_switched_off(OFF_FOR);
	CHECK(!fake_rtc_request());
	start();
	CHECK_INT(rtc_state(), RTC_STATE_OK);
	CHECK_INT(now(), SET_TIME + OFF_FOR);
	CHECK_INT(rtc_last_mark(), asleep);
	CHECK_INT(hal_rtc_mark_get(), HAL_RTC_MARK(HAL_RTC_MARK_AWAKE, 0, 0));
	CHECK_INT(rtc_last_mark(), asleep);

	CHECK_INT(hal_rtc_alarm_set(SET_TIME + 1000000), 0);
	hal_rtc_mark_set(asleep);
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	CHECK_INT(at, SET_TIME + 1000000);
	CHECK(fake_rtc_closed());
}

/* The time is lost once after a supply drop, not at every start. */
static void test_rtcbad(void) {
	fake_rtc_power_on_reset();
	start();
	CHECK_INT(rtc_write(SET_TIME), 0);
	fake_rtc_supply_drop();
	start();
	CHECK(rtc_clock_started());
	CHECK_INT(rtc_state(), RTC_STATE_RESET);
	CHECK(!fake_rtc_rtcbad());
	CHECK_INT(now(), HAL_RTC_DEFAULT_TIME);

	CHECK_INT(rtc_write(SET_TIME), 0);
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK(!rtc_clock_started());
	CHECK_INT(rtc_state(), RTC_STATE_OK);
	CHECK_INT(now(), SET_TIME + OFF_FOR);
}

static void test_stopped_counter(void) {
	fake_rtc_power_on_reset();
	fake_rtc_counter_stopped();
	start();
	CHECK(!rtc_clock_started());
	CHECK_INT(rtc_state(), RTC_STATE_RESET);
	CHECK_INT(now(), HAL_RTC_DEFAULT_TIME);
}

static void test_guess(void) {
	fake_rtc_power_on_reset();
	start();
	rtc_next_is_guess();
	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(rtc_state(), RTC_STATE_NOT_SET);
	CHECK(fake_rtc_closed() && fake_rtc_counting());
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK_INT(rtc_state(), RTC_STATE_NOT_SET);
	CHECK_INT(now(), SET_TIME + OFF_FOR);
	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(rtc_state(), RTC_STATE_OK);
	CHECK_INT(fake_rtc_alarm(), 0xffffad00);
}

static void test_snapshot(void) {
	uint64_t us;

	fake_rtc_power_on_reset();
	start();
	CHECK_INT(rtc_write(SET_TIME), 0);
	fake_rtc_half_second();
	unsigned writes = fake_rtc_cnt_writes();
	CHECK(hal_rtc_snapshot(&us));
	CHECK(us == (uint64_t)SET_TIME * 1000000u + 500000u);
	CHECK(fake_rtc_closed());
	CHECK(fake_rtc_counting());
	fake_rtc_supply_drop();
	CHECK(!hal_rtc_snapshot(&us));
	CHECK(fake_rtc_rtcbad());
	CHECK_INT(fake_rtc_cnt_writes(), writes);
	CHECK_INT(fake_rtc_alarm(), 0xffffad00);
}

static void test_alarm(void) {
	uint32_t at = 0;

	fake_rtc_power_on_reset();
	start();
	CHECK_INT(hal_rtc_alarm_set(SET_TIME + 60), -EAGAIN); /* the marker of a time never set stays */
	CHECK_INT(fake_rtc_alarm(), 0xffffadad);
	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 0);
	CHECK_INT(hal_rtc_alarm_set(0xffffadad), -EINVAL);
	CHECK_INT(hal_rtc_alarm_set(SET_TIME + 60), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	CHECK_INT(at, SET_TIME + 60);
	CHECK(!hal_rtc_alarm_fired());

	/* Another clock setting keeps it. */
	CHECK_INT(rtc_write(SET_TIME + 10), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	CHECK_INT(at, SET_TIME + 60);

	/* It switches the phone on: known at that start, off for the next. */
	fake_rtc_switched_off(OFF_FOR);
	CHECK(fake_rtc_request());
	CHECK(hal_rtc_alarm_fired());
	start();
	CHECK(rtc_alarm_started());
	CHECK(!fake_rtc_request());
	CHECK_INT(hal_rtc_alarm_get(&at), 0);
	CHECK_INT(rtc_state(), RTC_STATE_OK);
	CHECK_INT(now(), SET_TIME + 10 + OFF_FOR);
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK(!rtc_alarm_started());

	/* One still to come outlives a start in which nobody arms it again, as before a crash. */
	uint32_t later = now() + 2 * OFF_FOR;
	CHECK_INT(rtc_alarm_arm(later), 0);
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK(!rtc_alarm_started());
	CHECK_INT(rtc_alarm_started_at(), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	fake_rtc_switched_off(2 * OFF_FOR);
	CHECK(hal_rtc_alarm_fired());
	start();
	CHECK(rtc_alarm_started());
	CHECK_INT(rtc_alarm_started_at(), later);

	CHECK_INT(rtc_alarm_arm(now() + 60), 0);
	CHECK_INT(rtc_alarm_disarm(), 0);
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK(!rtc_alarm_started());

	/* The clock is set beyond it: it doesn't fire, and is off after the next start. */
	CHECK_INT(rtc_alarm_arm(now() + 60), 0);
	CHECK_INT(rtc_write(now() + 120), 0);
	fake_rtc_switched_off(OFF_FOR);
	CHECK(!hal_rtc_alarm_fired());
	start();
	CHECK_INT(hal_rtc_alarm_get(&at), 0);

	/* A time that is only a guess has no alarm. */
	CHECK_INT(hal_rtc_alarm_set(now() + 60), 0);
	rtc_next_is_guess();
	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 0);
	fake_rtc_switched_off(OFF_FOR);
	start();
	CHECK_INT(rtc_state(), RTC_STATE_NOT_SET);
	CHECK(!rtc_alarm_started());
	CHECK(fake_rtc_closed());
}

/* ALARM without ALARMIE is no alarm, whatever it holds: a mark, or a time to come. */
static void test_left_in_alarm(void) {
	const uint32_t left[] = {HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0),
	        HAL_RTC_MARK(HAL_RTC_MARK_ASLEEP, 95, 3), HAL_RTC_MARK(HAL_RTC_MARK_REPORT, 0, 0),
	        SET_TIME + 3 * OFF_FOR};
	uint32_t at;

	for (unsigned i = 0; i < sizeof(left) / sizeof(left[0]); i++) {
		fake_rtc_power_on_reset();
		start();
		CHECK_INT(rtc_write(SET_TIME), 0);
		fake_rtc_alarm_left(left[i]);
		fake_rtc_switched_off(OFF_FOR);
		start();
		CHECK_INT(rtc_state(), RTC_STATE_OK);
		CHECK_INT(now(), SET_TIME + OFF_FOR);
		CHECK(!rtc_alarm_started());
		CHECK_INT(rtc_alarm_started_at(), 0);
		CHECK_INT(hal_rtc_alarm_get(&at), 0);
		CHECK_INT(fake_rtc_alarm(), left[i]);
		rtc_alarm_going_off();
		CHECK_INT(rtc_write(now()), 0);
		CHECK_INT(hal_rtc_alarm_get(&at), 0);
		CHECK_INT(fake_rtc_alarm(), left[i]);

		/* An alarm over it switches the phone on. */
		uint32_t due = now() + 60;
		CHECK_INT(rtc_alarm_arm(due), 0);
		rtc_alarm_going_off();
		CHECK_INT(hal_rtc_alarm_get(&at), 1);
		CHECK_INT(at, due);
		hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0)); /* as the switch-off does */
		CHECK_INT(fake_rtc_alarm(), due);
		fake_rtc_switched_off(OFF_FOR);
		CHECK(hal_rtc_alarm_fired());
		start();
		CHECK(rtc_alarm_started());
		CHECK_INT(rtc_alarm_started_at(), due);

		/* It in the register again once the alarm is off. */
		CHECK_INT(rtc_alarm_arm(now() + 60), 0);
		CHECK_INT(rtc_alarm_disarm(), 0);
		if (left[i] >> 24 == HAL_RTC_MARK_ID)
			hal_rtc_mark_set(left[i]);
		else
			fake_rtc_alarm_left(left[i]);
		CHECK_INT(fake_rtc_alarm(), left[i]);
		CHECK_INT(hal_rtc_alarm_get(&at), 0);
		fake_rtc_switched_off(2 * OFF_FOR);
		CHECK(!hal_rtc_alarm_fired());
		start();
		CHECK(!rtc_alarm_started());
		CHECK_INT(rtc_state(), RTC_STATE_OK);
	}
}

/* Equality only: an alarm due while the phone goes off. */
static void test_alarm_going_off(void) {
	uint32_t at, t;

	fake_rtc_power_on_reset();
	start();
	/* Without a set time it waits for one. */
	CHECK_INT(rtc_alarm_arm(SET_TIME + 60), -EAGAIN);
	CHECK_INT(fake_rtc_alarm(), 0xffffadad);
	CHECK_INT(rtc_write(SET_TIME), 0);
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	CHECK_INT(at, SET_TIME + 60);

	t = now();
	rtc_alarm_going_off();
	CHECK_INT(hal_rtc_alarm_get(&at), 1);
	CHECK_INT(at, SET_TIME + 60); /* far enough */
	for (int off = -20; off <= 3; off++) {
		CHECK_INT(rtc_alarm_arm(t + off), 0);
		rtc_alarm_going_off();
		CHECK_INT(hal_rtc_alarm_get(&at), 1);
		CHECK(at >= t + 5 && at <= t + 10);
	}
	fake_rtc_switched_off(60);
	start();
	CHECK(rtc_alarm_started());
	/* One of long ago doesn't bring the phone back. */
	t = now();
	CHECK_INT(rtc_alarm_arm(t - 3600), 0);
	rtc_alarm_going_off();
	fake_rtc_switched_off(60);
	start();
	CHECK(!rtc_alarm_started());
}

int main(void) {
	test_alarm();
	test_alarm_going_off();
	test_left_in_alarm();
	test_snapshot();
	test_guess();
	test_time_survives();
	test_never_set();
	test_mark();
	test_rtcbad();
	test_stopped_counter();
	return check_result("test_rtc");
}
