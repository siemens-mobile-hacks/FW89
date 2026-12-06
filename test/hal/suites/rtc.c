/* SPDX-License-Identifier: MIT */
/*
 * hal/rtc: the stock start sequence, a running counter of plausible seconds, a write read back,
 * and the time restored afterwards. The counter must count one per second of STM time.
 */
#include <stdint.h>

#include <hal/rtc.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "../tap.h"

/* Seconds; the emulator seeds the counter with the host's time. */
#define PLAUSIBLE_MIN 1767225600u /* 2026-01-01 */
#define PLAUSIBLE_MAX 4102444800u /* 2100-01-01 */
#define OFFSET        100000u

/* A shell register, with the RTC interface enabled as hal/rtc does it. */
static uint32_t shell(volatile uint32_t *reg) {
	SCU_RTCIF = 0xAA;
	uint32_t v = *reg;
	SCU_RTCIF = 0;
	return v;
}

static void wait_us(uint32_t us) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start < us)
		hal_pmic_wdt_poll();
}

HALTEST_SUITE(rtc) {
	if (hal_rtc_start()) {
		tap_diag("32 kHz oscillator started: waiting %u us", HAL_RTC_OSC_STARTUP_US);
		wait_us(HAL_RTC_OSC_STARTUP_US);
	}
	hal_rtc_clock_enable();
	uint32_t ctrl = shell(&RTC_CTRL);
	tap_eq_u32("CTRL: PU32K and CLK32KEN on, RTCBAD clear", RTC_CTRL_PU32K | RTC_CTRL_CLK32KEN,
	        ctrl & (RTC_CTRL_PU32K | RTC_CTRL_CLK32KEN | RTC_CTRL_RTCBAD));

	uint32_t t0 = 0;
	int state = hal_rtc_read(&t0);
	tap_diag("state %d, counter %u", state, (unsigned)t0);
	tap_ok(state >= 0, "hal_rtc_read");
	if (state == HAL_RTC_OK)
		tap_in_range("counter is a plausible time", t0, PLAUSIBLE_MIN, PLAUSIBLE_MAX);
	else
		tap_skip("counter is a plausible time", "the RTC was reset to the default time");
	tap_eq_u32("CON: RUN and PRE", RTC_CON_RUN | RTC_CON_PRE,
	        shell(&RTC_CON) & (RTC_CON_RUN | RTC_CON_PRE));

	uint32_t s0 = hal_stm_us(), t1 = 0;
	wait_us(2100000);
	hal_rtc_read(&t1);
	uint32_t elapsed = (hal_stm_us() - s0 + 500000) / 1000000;
	tap_diag("%u s later the counter is %u", (unsigned)elapsed, (unsigned)t1);
	tap_in_range("counts seconds", t1 - t0, elapsed - 1, elapsed + 1);

	uint32_t t2 = 0;
	s0 = hal_stm_us();
	tap_eq_u32("hal_rtc_write", 0, (uint32_t)hal_rtc_write(t1 + OFFSET));
	tap_eq_u32("read after the write", HAL_RTC_OK, (uint32_t)hal_rtc_read(&t2));
	tap_in_range("reads back the written time", t2, t1 + OFFSET, t1 + OFFSET + 1);
	tap_ok(shell(&RTC_ALARM) != 0xFFFFADADu, "ALARM doesn't carry the never-set marker");

	uint32_t back = t1 + (hal_stm_us() - s0 + 500000) / 1000000;
	hal_rtc_write(back);
	hal_rtc_read(&t2);
	tap_in_range("time restored", t2, back, back + 1);
}
