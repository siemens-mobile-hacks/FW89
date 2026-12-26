/* SPDX-License-Identifier: MIT */
/* The RTC behind CLOCK_REALTIME (platform/rtc.h). */
#include <errno.h>
#include <stdint.h>

#include <hal/rtc.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/rtc.h>

static enum rtc_state state = RTC_STATE_NONE;
static bool clock_started;
static volatile bool guess;
static volatile int zone;

static enum rtc_state from_hal(int ret) {
	switch (ret) {
		case HAL_RTC_OK:
			return RTC_STATE_OK;
		case HAL_RTC_NOT_SET:
			return RTC_STATE_NOT_SET;
		case HAL_RTC_RESTARTED:
			return RTC_STATE_RESET;
		default:
			return RTC_STATE_NONE;
	}
}

int rtc_start(void) {
	clock_started = hal_rtc_start();
	if (clock_started) {
		uint32_t start = hal_stm_us();

		while (hal_stm_us() - start < HAL_RTC_OSC_STARTUP_US)
			hal_pmic_wdt_poll();
	}
	hal_rtc_clock_enable();

	uint32_t seconds;
	int ret = hal_rtc_read(&seconds);
	state = from_hal(ret);
	return ret < 0 ? ret : 0;
}

bool rtc_clock_started(void) {
	return clock_started;
}

enum rtc_state rtc_state(void) {
	return state;
}

int rtc_read(uint32_t *seconds) {
	if (state == RTC_STATE_NONE) {
		*seconds = HAL_RTC_DEFAULT_TIME;
		return -ENODEV;
	}

	int ret = hal_rtc_read(seconds);
	if (ret < 0) {
		*seconds = HAL_RTC_DEFAULT_TIME;
		return ret;
	}
	if (ret == HAL_RTC_RESTARTED)
		state = RTC_STATE_RESET;
	return 0;
}

int rtc_write(uint32_t seconds) {
	if (state == RTC_STATE_NONE)
		return -ENODEV;

	int ret = hal_rtc_write(seconds);
	if (ret == 0)
		state = guess && hal_rtc_unset() == 0 ? RTC_STATE_NOT_SET : RTC_STATE_OK;
	guess = false;
	return ret;
}

void rtc_next_is_guess(void) {
	guess = true;
}

const char *rtc_state_name(enum rtc_state s) {
	switch (s) {
		case RTC_STATE_OK:
			return "ok";
		case RTC_STATE_NOT_SET:
			return "not-set";
		case RTC_STATE_RESET:
			return "reset";
		default:
			return "none";
	}
}

void rtc_set_zone(int minutes) {
	zone = minutes;
}

int rtc_zone(void) {
	return zone;
}
