/* SPDX-License-Identifier: MIT */
/* The SGOLD2 phones' switch-off and restart (doc/hw/pmic.md "Switching off", doc/hw/watchdog.md facts
 * 24-30); the SGOLD phones': sgold_power.c. */
#include <errno.h>
#include <stdbool.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rtc.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <siegsm/sim.h>

#include "going_off.h"

#define RESTART_DRAIN_MS 500u
#define OFF_DRAIN_MS     30u

static _Noreturn void switch_off(bool drain) {
	power_stop_flash_writes();
	hal_log(HAL_LOG_INFO, "power: off");
	/* The final watchdog loop masks IRQs. A full 256-byte TX queue needs 23 ms at
	   115200 baud. Never wait for the console on a low battery or a fault. */
	if (drain)
		platform_console_drain(OFF_DRAIN_MS);
	power_last_steps();
	power_charge_end();
	dsp_pcm_shutdown();
	dsp_power_down();
	int ret = hal_pmic_switch_off_supplies();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: SUPPLY_ENABLE_1 failed (%d)", ret);
	if (display_torch_available())
		(void)display_backlight_prepare_reset();
	else
		display_backlight_set(0);
	display_off();
	hal_pmic_charge_uc_low(); /* already, by power_charge_end(); here as in the stock */

	rtc_alarm_going_off();
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	/* The stock order (doc/hw/pmic.md, "Switching off"): the request, then the watchdog loop. */
	ret = pmic_power_off();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed (%d)", ret);
	hal_pmic_wdt_force_off(ret == 0);
}

void power_off(void) {
	switch_off(false);
}

void power_off_with_console_drain(void) {
	switch_off(true);
}

int power_charge_only(void) {
	int ret = hal_pmic_switch_off_supplies();
	int dsp = dsp_park();

	hal_log(ret < 0 ? HAL_LOG_ERR : HAL_LOG_INFO, "power: charge-only supplies %d dsp %d", ret,
	        dsp);
	return ret;
}

/* The stock's restart sends the DSP nothing; the reset stops it (doc/hw/watchdog.md fact 27). */
void power_restart(void) {
	power_stop_flash_writes();
	/* Allow one SIM answer timeout. A reset must not interrupt a live exchange. */
	int sim = sim_prepare_reset(2000);
	if (sim < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: SIM shutdown failed (%d), switching off", sim);
		power_off();
	}
	hal_log(HAL_LOG_INFO, "power: restart: SIM %s", sim ? "supply off" : "inactive");
	power_last_steps();
	power_charge_end();
	dsp_pcm_shutdown();
	if (display_backlight_prepare_reset() < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: boost not confirmed off, switching off");
		power_off();
	}
	hal_log(HAL_LOG_INFO,
	        "power: restart: SCU reset as the stock's (PM_WADOG low >= 450 ms, caches and MMU off, "
	        "flash async, clocks on the oscillator)");
	platform_console_drain(RESTART_DRAIN_MS);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	hal_scu_reset();
}
