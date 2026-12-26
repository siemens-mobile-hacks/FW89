/* SPDX-License-Identifier: MIT */
/*
 * The RTC across restarts (doc/hw/rtc.md): hal/src/rtc/rtc.c and platform/rtc/rtc_time.c on
 * fake/fake_rtc.c, whose registers survive a restart as they do while the battery is in. A time
 * that was set comes back at the next start without a CNT write or the oscillator's wait; a
 * power loss and an RTCBAD (supply drop) reset the counter once and clear RTCBAD, so the start
 * after that finds the clock running. Built for the PMB8875 (SGOLD) and the PMB8876 (SGOLD2).
 */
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

int main(void) {
	test_snapshot();
	test_guess();
	test_time_survives();
	test_never_set();
	test_rtcbad();
	test_stopped_counter();
	return check_result("test_rtc");
}
