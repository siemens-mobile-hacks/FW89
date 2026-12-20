/* SPDX-License-Identifier: MIT */
/*
 * NuttX's lower-resolution RTC interface (CONFIG_RTC without RTC_HIRES or RTC_DATETIME) on
 * platform/rtc: clock_initialize() reads it into CLOCK_REALTIME, clock_settime() writes it.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include <nuttx/arch.h>

#include <nuttx/clock.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <platform/rtc.h>
#include <platform/sleep_time.h>

volatile bool g_rtc_enabled;

static uint64_t last_rtc_us;
static int64_t adjustment_us;
static uint32_t previous_ref;

bool hal_os_sleep_sync(uint32_t refout) {
	uint64_t now;

	if (!g_rtc_enabled || !hal_rtc_snapshot(&now))
		return false;
	if (last_rtc_us && now >= last_rtc_us)
		adjustment_us += sleep_rtc_adjust(now - last_rtc_us, previous_ref);
	else
		adjustment_us = 0;
	last_rtc_us = now;
	previous_ref = refout;
	int64_t corrected = (int64_t)now + adjustment_us;
	struct timespec tp = {
	        .tv_sec = corrected / 1000000,
	        .tv_nsec = (corrected % 1000000) * 1000,
	};
	clock_synchronize(&tp);
	return true;
}

int up_rtc_initialize(void) {
	int ret = rtc_start();

	g_rtc_enabled = ret == 0;
	return ret;
}

time_t up_rtc_time(void) {
	uint32_t seconds;

	rtc_read(&seconds);
	return (time_t)seconds;
}

int up_rtc_settime(const struct timespec *tp) {
	if (tp->tv_sec < 0 || tp->tv_sec > UINT32_MAX)
		return -EINVAL;
	int ret = rtc_write((uint32_t)tp->tv_sec);
	if (ret == 0)
		last_rtc_us = 0;
	return ret;
}
