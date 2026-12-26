/* SPDX-License-Identifier: MIT */
/* The RTC behind CLOCK_REALTIME (platform/rtc.h). */
#include <errno.h>
#include <stdint.h>
#include <time.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/rtc.h>

static enum rtc_state state = RTC_STATE_NONE;
static bool clock_started;
static volatile bool guess;
static uint32_t alarm_start; /* the time of the alarm that had fired, or 0 */
static uint32_t armed;       /* the alarm wanted, or 0: rtc_write() runs on another thread */

/* The PMIC's watchdog can take 3 s to switch the phone off. */
#define OFF_S 6u
/* One that is longer past was dealt with, or the clock was set. */
#define OFF_LATE_S 600u
static const struct rtc_zone *volatile zone;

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
	if (ret < 0)
		return ret;

	uint32_t at = 0;
	int alarm = hal_rtc_alarm_get(&at);
	bool fired = hal_rtc_alarm_fired();
	alarm_start = fired ? (alarm == 1 && at ? at : seconds) : 0;
	armed = alarm == 1 && !fired && at > seconds ? at : 0;
	if (fired || (alarm != 0 && !armed))
		hal_rtc_alarm_disable();
	return 0;
}

uint32_t rtc_last_mark(void) {
	static uint32_t mark;
	static bool read;

	if (!read) {
		read = true;
		mark = hal_rtc_mark_get();
		hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_AWAKE, 0, 0));
	}
	return mark;
}

bool rtc_alarm_started(void) {
	return alarm_start != 0;
}

uint32_t rtc_alarm_started_at(void) {
	return alarm_start;
}

int rtc_alarm_arm(uint32_t seconds) {
	if (state == RTC_STATE_NONE)
		return -ENODEV;
	hal_irqstate_t irq = hal_irq_save();
	int ret = hal_rtc_alarm_set(seconds);
	if (ret == 0 || ret == -EAGAIN)
		armed = seconds;
	hal_irq_restore(irq);
	return ret;
}

int rtc_alarm_disarm(void) {
	if (state == RTC_STATE_NONE)
		return -ENODEV;
	hal_irqstate_t irq = hal_irq_save();
	armed = 0;
	int ret = hal_rtc_alarm_disable();
	hal_irq_restore(irq);
	return ret;
}

void rtc_alarm_going_off(void) {
	uint32_t now;
	if (!armed || state == RTC_STATE_NONE || hal_rtc_read(&now) != HAL_RTC_OK)
		return;
	if (armed < now + OFF_S && now < armed + OFF_LATE_S)
		hal_rtc_alarm_set(now + OFF_S);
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

	hal_irqstate_t irq = hal_irq_save();
	int ret = hal_rtc_write(seconds);
	if (ret == 0)
		state = guess && hal_rtc_unset() == 0 ? RTC_STATE_NOT_SET : RTC_STATE_OK;
	if (ret == 0 && armed)
		hal_rtc_alarm_set(armed);
	guess = false;
	hal_irq_restore(irq);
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

void rtc_set_zone(const struct rtc_zone *z) {
	zone = z;
}

time_t rtc_local(time_t utc) {
	const struct rtc_zone *z = zone;
	return z ? (time_t)(z->local(utc / 60) * 60 + utc % 60) : utc;
}

time_t rtc_utc(time_t local) {
	const struct rtc_zone *z = zone;
	return z ? (time_t)(z->utc(local / 60) * 60 + local % 60) : local;
}
