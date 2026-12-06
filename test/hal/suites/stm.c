/* SPDX-License-Identifier: MIT */
/*
 * STM and the time calls of hal/os.h (hal_time_us, hal_udelay, hal_msleep). The STM rate is
 * measured against GPTU0 timer T2, which counts the 26 MHz FPI2 clock (doc/hw/timers.md fact 4).
 */
#include <stdbool.h>
#include <stdint.h>

#include <pmb887x.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "../tap.h"

#define FPI2_HZ        26000000u
#define RATE_WINDOW_US 500000u
/* Generous: in the emulator the host can stall a busy loop now and then. */
#define DELAY_SLACK_US 5000u

/* T2 as one free-running 32-bit up-counter. */
static void gptu_t2_start(void) {
	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T2CON(GPTU0) = 0;
	GPTU_T2RCCON(GPTU0) = 0;
	GPTU_T2(GPTU0) = 0;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR;
}

static void gptu_t2_stop(void) {
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR;
}

static void test_rate(void) {
	gptu_t2_start();
	hal_irqstate_t state = hal_irq_save();
	uint32_t stm0 = hal_stm_us(), t0 = GPTU_T2(GPTU0);
	while (hal_stm_us() - stm0 < RATE_WINDOW_US)
		hal_pmic_wdt_poll();
	uint32_t stm1 = hal_stm_us(), t1 = GPTU_T2(GPTU0);
	hal_irq_restore(state);
	gptu_t2_stop();

	uint32_t gptu_us = (uint32_t)((uint64_t)(t1 - t0) * 1000000u / FPI2_HZ);
	uint32_t stm_us = stm1 - stm0;
	tap_diag("%u us of STM = %u GPTU0 counts = %u us at 26 MHz", (unsigned)stm_us,
	        (unsigned)(t1 - t0), (unsigned)gptu_us);
	tap_in_range("STM counts 1 MHz against GPTU0 on FPI2 (within 1 %)", gptu_us,
	        stm_us - stm_us / 100, stm_us + stm_us / 100);
}

static void test_consistency(void) {
	uint32_t lo = hal_stm_us();
	uint64_t wide = hal_stm_us64();
	uint32_t hi = hal_stm_us();
	tap_ok((uint32_t)wide - lo <= hi - lo, "hal_stm_us64's low word is hal_stm_us");

	uint64_t t = hal_time_us(), previous = t;
	bool monotonic = true;
	for (int i = 0; i < 20000; i++) {
		t = hal_time_us();
		monotonic = monotonic && t >= previous;
		previous = t;
	}
	tap_ok(monotonic, "hal_time_us never goes back over 20000 reads");

	uint64_t start = hal_time_us();
	uint32_t stm_start = hal_stm_us();
	while (hal_stm_us() - stm_start < 5000)
		;
	uint64_t elapsed = hal_time_us() - start;
	tap_in_range("hal_time_us advances with the STM (5 ms)", (uint32_t)elapsed, 5000,
	        5000 + DELAY_SLACK_US);
}

static void test_delays(void) {
	static const uint32_t delays_us[] = {1, 50, 1000, 20000};

	for (unsigned i = 0; i < sizeof(delays_us) / sizeof(delays_us[0]); i++) {
		uint32_t us = delays_us[i];
		uint32_t start = hal_stm_us();
		hal_udelay(us);
		uint32_t elapsed = hal_stm_us() - start;
		tap_ok(elapsed >= us && elapsed <= us + DELAY_SLACK_US, "hal_udelay(%u) lasts %u us",
		        (unsigned)us, (unsigned)elapsed);
	}

	uint64_t start = hal_time_us();
	hal_msleep(1500);
	uint32_t elapsed_ms = (uint32_t)((hal_time_us() - start) / 1000);
	tap_in_range("hal_msleep(1500) lasts 1500 ms and keeps the phone alive", elapsed_ms, 1500,
	        1500 + DELAY_SLACK_US / 1000);
}

HALTEST_SUITE(stm) {
	test_rate();
	test_consistency();
	test_delays();
}
