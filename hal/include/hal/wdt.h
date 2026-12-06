/* SPDX-License-Identifier: MIT */
/* PMIC window watchdog on PM_WADOG (doc/hw/watchdog.md). hal_boot_early() starts it. */
#pragma once

#include <stdbool.h>

/*
 * The pin is toggled every HAL_PMIC_WDT_PERIOD_US, inside the window the stock firmware and the
 * bsp show to work (450 ms to 2.2 s between toggles).
 */
#define HAL_PMIC_WDT_PERIOD_US 1000000u
#define HAL_PMIC_WDT_MIN_US    450000u
#define HAL_PMIC_WDT_MAX_US    2200000u

/*
 * Toggles the pin if a period has passed since the last toggle, otherwise does nothing; returns
 * whether it toggled. Call it at least every HAL_PMIC_WDT_MAX_US - HAL_PMIC_WDT_PERIOD_US.
 */
bool hal_pmic_wdt_poll(void);
