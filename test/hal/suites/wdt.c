/* SPDX-License-Identifier: MIT */
/*
 * The PMIC window watchdog (hal/wdt.h, doc/hw/watchdog.md): the pin's set-up and the timing of
 * hal_pmic_wdt_poll's toggles. tools/emu/haltest.py also checks every toggle of the run in the
 * emulator's GPIO trace.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "../tap.h"

#define TOGGLES 3
/* How late a toggle may come when the caller polls continuously; the emulator's host can stall. */
#define POLL_SLACK_US 5000u
/* next_toggle() reads the time after the poll returns, a microsecond or so after the poll's own. */
#define READ_SLACK_US 2u

#define PIN       GPIO_PIN(FW89_GPIO_PM_WADOG)
#define PIN_SETUP (GPIO_PS_MANUAL | GPIO_DIR_OUT | BIT(11))

/* Polls until a toggle and stores its STM time; false if none came within HAL_PMIC_WDT_MAX_US. */
static bool next_toggle(uint32_t *at) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start < HAL_PMIC_WDT_MAX_US) {
		if (hal_pmic_wdt_poll()) {
			*at = hal_stm_us();
			return true;
		}
	}
	return false;
}

HALTEST_SUITE(wdt) {
	tap_eq_u32("PM_WADOG is a software-driven output with bit 11 set (watchdog.md fact 14)",
	        PIN_SETUP, PIN & ~GPIO_DATA);

	uint32_t level = PIN & GPIO_DATA;
	uint32_t at = 0;
	if (!tap_ok(next_toggle(&at), "hal_pmic_wdt_poll toggles within %u us", HAL_PMIC_WDT_MAX_US))
		return;
	tap_ok((PIN & GPIO_DATA) != level, "the toggle flips PM_WADOG");
	tap_ok(!hal_pmic_wdt_poll(), "a poll right after a toggle does nothing");

	uint32_t min = UINT32_MAX, max = 0;
	for (int i = 0; i < TOGGLES; i++) {
		uint32_t next = 0;
		if (!next_toggle(&next)) {
			max = UINT32_MAX;
			break;
		}
		uint32_t interval = next - at;
		min = interval < min ? interval : min;
		max = interval > max ? interval : max;
		at = next;
	}
	tap_diag("%d toggles polled continuously: %u..%u us apart", TOGGLES, (unsigned)min,
	        (unsigned)max);
	tap_ok(min + READ_SLACK_US >= HAL_PMIC_WDT_PERIOD_US &&
	                max <= HAL_PMIC_WDT_PERIOD_US + POLL_SLACK_US,
	        "toggles come every HAL_PMIC_WDT_PERIOD_US");
	tap_ok(min >= HAL_PMIC_WDT_MIN_US && max <= HAL_PMIC_WDT_MAX_US,
	        "toggles stay inside the PMIC's window");
}
