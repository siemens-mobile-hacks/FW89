/* SPDX-License-Identifier: MIT */
/* PMIC window watchdog on PM_WADOG (doc/hw/watchdog.md). hal_boot_early() starts it. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * The pin is toggled every HAL_PMIC_WDT_PERIOD_US, inside the window the stock firmware and the
 * bsp show to work: 450 ms to 2.2 s between toggles, on SGOLD 600 ms to 2.2 s
 * (doc/hw/watchdog.md fact 17, doc/hw/sgold-s66-power.md "Restart").
 */
#define HAL_PMIC_WDT_PERIOD_US 1000000u
#ifdef FW89_SGOLD_ONLY
#define HAL_PMIC_WDT_MIN_US 600000u
#else
#define HAL_PMIC_WDT_MIN_US 450000u
#endif
#define HAL_PMIC_WDT_MAX_US    2200000u

/*
 * Toggles the pin if a period has passed since the last toggle, otherwise does nothing; returns
 * whether it toggled. Call it at least every HAL_PMIC_WDT_MAX_US - HAL_PMIC_WDT_PERIOD_US.
 * Interrupt-safe. Once a lease was given, it toggles only while the lease runs, and after a lease
 * ran out or hal_pmic_wdt_stop() it never toggles again.
 */
bool hal_pmic_wdt_poll(void);
/*
 * The stock's service (doc/hw/watchdog.md facts 16-17): called every HAL_PMIC_WDT_STOCK_PERIOD_US
 * (FW89's watchdog check), toggles if HAL_PMIC_WDT_MIN_US have passed since the last toggle; the
 * same lease rules as hal_pmic_wdt_poll().
 */
#define HAL_PMIC_WDT_STOCK_PERIOD_US 2200000u
bool hal_pmic_wdt_serve(void);
/*
 * From the OS tick (and, with interrupts masked too long, its FIQ). After the watchdog check has
 * served once it only steps in when no toggle came for almost HAL_PMIC_WDT_MAX_US: the check may
 * have come too soon after a sleep's own toggle, or be late; the lease outlasts the PMIC's window,
 * and the phone stays on until the lease says who is to blame. True: the lease has run out, no
 * hal_pmic_wdt_stop() before it.
 */
bool hal_pmic_wdt_tick(void);
/*
 * The same from SRAM with interrupts masked, calling nothing in flash: for code that runs while
 * the flash partition FW89 runs from reads status (the crash writer, hal/cfi.h).
 */
#ifdef __arm__
__attribute__((long_call))
#endif
bool hal_pmic_wdt_poll_sram(void);

/*
 * Before a sleep that stops the CPU and the tick (hal/sccu.h), with IRQ masked: the stock's
 * watchdog client (doc/hw/clocks.md fact 30, A04D1EE4): toggles now if HAL_PMIC_WDT_MIN_US have
 * passed since the last toggle, and returns how long the sleep may last so that the next toggle
 * is still due within HAL_PMIC_WDT_MAX_US, and so that the lease (hal_pmic_wdt_lease()) has
 * HAL_PMIC_WDT_LEASE_MARGIN_US left at the wake-up for its renewal, which the sleep may have
 * deferred. UINT32_MAX once serving has stopped.
 */
#define HAL_PMIC_WDT_LEASE_MARGIN_US 200000u
uint32_t hal_pmic_wdt_sleep_us(void);

/*
 * Lets hal_pmic_wdt_poll() serve for the next us microseconds (the watchdog policy in
 * doc/hw/watchdog.md, "FW89's policy"). Without any lease it serves forever, as os/bare does.
 * Returns false if serving has already stopped.
 */
bool hal_pmic_wdt_lease(uint32_t us);
/*
 * The report of a hang or crash is about to be written: serving goes on for at most US more, also
 * after a stop, once. Every later call does nothing.
 */
void hal_pmic_wdt_last_lease(uint32_t us);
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
 * Restarts the phone as the stock firmware does (doc/hw/watchdog.md facts 24-33): IRQ and FIQ
 * masked, every VIC source off; PM_WADOG left low with its last edge at least
 * HAL_PMIC_WDT_MIN_US old (up to twice that of waiting); D-cache cleaned, caches and MMU off; the
 * SRAM restart record set for normal stock startup on S68 and EL71 RAM boots and cleared otherwise;
 * RF_CLK parked, the flash windows CS0 and CS2 asynchronous
 * with the stock's restart timing; every clock on the oscillator (on SGOLD with the PLL's registers
 * as the stocks leave them, doc/hw/sgold-s66-power.md "Restart"); then the SCU's
 * ENDINIT cleared, SCU_BOOT_FLAG = 0 and SCU_RST_CON = 0. The boot ROM starts again and the
 * bootcore boots the flash's firmware (in a RAM boot: the stock one). The caller syncs files and
 * drains the console first. Never returns.
 */
void hal_scu_reset(void) __attribute__((noreturn));
/* What that restart takes with it, for a program that restarts the phone in FW89's place
 * (os/updater): the flash timing, and in a RAM boot the address of the restart record the stock
 * firmware wants, or 0. */
uint32_t hal_boot_ebu_reset_busap(void);
uint32_t hal_reset_record(void);
/* SCU_RST_SR: what started the phone. */
#define HAL_RESET_POWER (1u << 31 | 1u << 27) /* switched on, or the supply came */
uint32_t hal_reset_status(void);
/* Whether this start followed this image's hal_scu_reset(), as the stock's restart record tells it
 * (doc/hw/watchdog.md fact 35). The first call reads and clears the mark in SRAM. */
bool hal_was_restarted(void);
