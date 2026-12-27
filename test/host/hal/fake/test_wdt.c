/* SPDX-License-Identifier: MIT */
/*
 * The PMIC watchdog's toggles (hal/src/boot/wdt.c) on a fake STM and pin, driven as the phone does:
 * the OS tick every 10 ms, the watchdog thread's check every 2.18 s, and deep sleeps, each of which
 * toggles before it starts. Whatever the sleeps' place between two checks, the gaps stay in the
 * window the stock keeps (doc/hw/watchdog.md facts 16-17).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <pmb887x.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/watchdog.h>

#include "../../../../hal/src/boot/boot-internal.h"
#include "../../lib/check.h"

#define TICK_US  10000u
#define CHECK_US (WATCHDOG_CHECK_MS * 1000u)
#define LEASE_US (WATCHDOG_LEASE_MS * 1000u)

static volatile uint32_t pin, other;
volatile uint32_t hal_stm_offset_lo;
static uint32_t now_us, level, toggled_us, shortest, longest;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	return addr == 0xF4300118u /* GPIO_PIN62_PM_WADOG */ ? &pin : &other;
}

uint32_t hal_stm_us(void) {
	return now_us;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

static void watch(void) {
	if ((pin & GPIO_DATA) == level)
		return;
	const uint32_t gap = now_us - toggled_us;

	level = pin & GPIO_DATA;
	toggled_us = now_us;
	shortest = gap < shortest ? gap : shortest;
	longest = gap > longest ? gap : longest;
}

static void start(void) {
	hal_pmic_wdt_start();
	level = pin & GPIO_DATA;
	toggled_us = now_us;
	shortest = UINT32_MAX;
	longest = 0;
	CHECK(hal_pmic_wdt_lease(LEASE_US));
	/* The check's first toggle ends the start-up, in which the tick serves every second. */
	now_us += HAL_PMIC_WDT_MIN_US;
	hal_pmic_wdt_serve();
	watch();
}

static void tick(void) {
	now_us += TICK_US;
	CHECK(!hal_pmic_wdt_tick());
	watch();
}

static void check(void) {
	CHECK(hal_pmic_wdt_lease(LEASE_US));
	hal_pmic_wdt_serve();
	watch();
}

/* The phone sleeps until asleep_us after a check, then stays awake. */
static void awake_after_sleep(uint32_t asleep_us) {
	start();
	check();
	for (uint32_t t = 0; t < CHECK_US; t += TICK_US)
		tick();
	check();
	uint32_t next = now_us + CHECK_US;
	for (const uint32_t end = now_us + asleep_us; now_us < end;) {
		uint32_t us = hal_pmic_wdt_sleep_us();
		watch();
		us = us < end - now_us ? us : end - now_us;
		now_us += us < 500000u ? us : 500000u;
		CHECK(!hal_pmic_wdt_tick());
		watch();
	}
	for (int i = 0; i < 800; i++) {
		tick();
		if ((int32_t)(now_us - next) >= 0) {
			check();
			next += CHECK_US;
		}
	}
	CHECK(shortest >= WADOG_MIN_US); /* the stock's: doc/hw/watchdog.md */
	CHECK(longest <= HAL_PMIC_WDT_MAX_US);
	CHECK(longest >= CHECK_US);
}

/* Without a renewed lease the tick serves only until it runs out, and says so. */
static void lease_runs_out(void) {
	start();
	check();
	const uint32_t from = now_us;
	while (!hal_pmic_wdt_tick()) {
		watch();
		now_us += TICK_US;
	}
	CHECK_INT(now_us - from, LEASE_US);
	CHECK(longest <= HAL_PMIC_WDT_MAX_US);
	level = pin & GPIO_DATA;
	now_us += LEASE_US;
	hal_pmic_wdt_tick();
	hal_pmic_wdt_serve();
	CHECK_INT(pin & GPIO_DATA, level);
}

int main(void) {
	for (uint32_t us = 0; us < CHECK_US; us += TICK_US)
		awake_after_sleep(us);
	lease_runs_out();
	return check_result("test_wdt");
}
