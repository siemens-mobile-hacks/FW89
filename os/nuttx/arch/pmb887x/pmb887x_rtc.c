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

#include <platform/rtc.h>

volatile bool g_rtc_enabled;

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
	return rtc_write((uint32_t)tp->tv_sec);
}
