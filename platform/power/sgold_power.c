/* SPDX-License-Identifier: MIT */
/* The UI has stopped drawing and synced the filesystems. See doc/hw/pmic-stock-writes.md. */
#include <errno.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sgold.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>
#include <siegsm/sim.h>

#define FREEZE_MS        5000u
#define SIM_MS           2000u
#define RESTART_DRAIN_MS 500u

/* As power.c's: a cut inside an erase leaves a block half erased (doc/hw/nor-flash.md). */
static void stop_flash_writes(void) {
	int waited = flashmap_freeze(FREEZE_MS);
	if (waited < 0)
		hal_log(HAL_LOG_ERR, "power: a flash operation still running after %u ms", FREEZE_MS);
	else
		hal_log(HAL_LOG_INFO, "power: flash writes stopped (waited %d ms)", waited);
}

/* As the stocks do at a switch-off, so the panel doesn't fade out with its last picture as the supply
 * drops. At a restart, where they leave the light on, so it isn't lit without a picture. */
static void dark(void) {
#ifndef FW89_S66_RAM_LIGHT
	display_backlight_set(0);
#endif
	int ret = display_off();
	if (ret == -EIO)
		hal_log(HAL_LOG_WARN, "power: display off %d", ret);
}

/* The last steps wait for the PMIC's bus and the display bridge without a limit, and whoever holds them
 * may never run again (no priority inheritance). From here on nothing serves the PMIC's watchdog: if
 * they hang, it switches the phone off about 3 s later (WDT_TIME). */
static void last_steps(void) {
	hal_pmic_wdt_serve();
	watchdog_shutdown();
}

void power_off(void) {
#ifndef FW89_RAMBOOT
	power_charge_end();
#endif
	stop_flash_writes();
	hal_log(HAL_LOG_INFO, "power: off");
	rtc_alarm_going_off();
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	last_steps();
	dark();
	if (hal_sgold_power_off())
		hal_log(HAL_LOG_INFO, "power: power-off requested");
	else
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed");
	for (;;)
		hal_msleep(1000);
}

#ifndef FW89_RAMBOOT
bool power_was_reset(uint32_t *status) {
	*status = hal_reset_status();
	/* The emulator reports a hardware reset; a phone could call it a software one. */
	return !(*status & HAL_RESET_POWER);
}

/* The stocks restart with the switch-off's steps and then a reset in place of the PMIC's request
 * (doc/hw/sgold-s66-power.md "Restart"). A reset that doesn't come leaves PM_WADOG unserved, and the
 * PMIC switches the phone off. */
void power_restart(void) {
	power_charge_end();
	stop_flash_writes();
	int sim = sim_prepare_reset(SIM_MS);
	if (sim < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: SIM shutdown failed (%d), switching off", sim);
		power_off();
	}
	hal_log(HAL_LOG_INFO, "power: restart: SIM %s", sim ? "supply off" : "inactive");
	last_steps();
	dark();
	hal_log(HAL_LOG_INFO,
	        "power: restart: SCU reset as the stock's (PM_WADOG low >= 600 ms, caches and MMU off, "
	        "flash async, clocks on the oscillator)");
	platform_console_drain(RESTART_DRAIN_MS);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	hal_scu_reset();
}
#endif
