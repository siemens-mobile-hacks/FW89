/* SPDX-License-Identifier: MIT */
/* PMIC window watchdog on PM_WADOG (doc/hw/watchdog.md). hal_boot_early() starts it. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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
 * Interrupt-safe. Once a lease was given, it toggles only while the lease runs, and after a lease
 * ran out or hal_pmic_wdt_stop() it never toggles again.
 */
bool hal_pmic_wdt_poll(void);

/*
 * Lets hal_pmic_wdt_poll() serve for the next us microseconds (the watchdog policy in
 * doc/hw/watchdog.md, "FW89's policy"). Without any lease it serves forever, as os/bare does.
 * Returns false if serving has already stopped.
 */
bool hal_pmic_wdt_lease(uint32_t us);
/* Stops serving for good: the PMIC switches the phone off after its maximum time. */
void hal_pmic_wdt_stop(void);
/* Whether serving has stopped (stopped by hal_pmic_wdt_stop() or a lease ran out). */
bool hal_pmic_wdt_stopped(void);

/*
 * The stock firmware's switch-off loop (doc/hw/pmic.md facts 10-11, watchdog.md fact 18): with
 * interrupts masked, toggles whenever more than HAL_PMIC_WDT_FORCE_OFF_US have passed, below the
 * window's minimum, so that the PMIC switches off. With guarded, first one toggle if at least
 * HAL_PMIC_WDT_MIN_US have passed, as the stock does after a successful switch-off request.
 * Never returns.
 */
#define HAL_PMIC_WDT_FORCE_OFF_US 112500u
void hal_pmic_wdt_force_off(bool guarded) __attribute__((noreturn));

/*
 * Restarts the phone with the stock's reset (doc/hw/watchdog.md facts 24-26): interrupts masked,
 * the SCU's ENDINIT cleared, SCU_BOOT_FLAG = 0, then SCU_RST_CON = 0, a hardware reset with the
 * boot configuration from the pins. The boot ROM starts again and the bootcore boots the flash's
 * firmware (in a RAM boot: the stock one). The caller syncs files first. Never returns.
 */
void hal_scu_reset(void) __attribute__((noreturn));
