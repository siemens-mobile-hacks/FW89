/* SPDX-License-Identifier: MIT */
/* The UI has stopped drawing and synced the filesystems. See doc/hw/pmic-stock-writes.md. */
#include <errno.h>

#include <hal/clock.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rtc.h>
#include <hal/sgold.h>
#include <hal/tpu.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <siegsm/sim.h>

#include "going_off.h"

#define SIM_MS           2000u
#define RESTART_DRAIN_MS 500u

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

void power_off(void) {
	power_stop_flash_writes();
	hal_log(HAL_LOG_INFO, "power: off");
	power_last_steps();
#ifndef FW89_RAMBOOT
	power_charge_end();
#endif
	dark();
	rtc_alarm_going_off();
	/* The radio is off by now. If that failed, nothing publishes a transmit window any more. */
	hal_tpu_irq_enable(false);
	hal_tpu_mid_irq_enable(false);
	hal_tpu_crash_stop();
	/* Last, so that a hang before it isn't taken for a switch-off as asked. */
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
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
	power_stop_flash_writes();
	int sim = sim_prepare_reset(SIM_MS);
	if (sim < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: SIM shutdown failed (%d), switching off", sim);
		power_off();
	}
	hal_log(HAL_LOG_INFO, "power: restart: SIM %s", sim ? "supply off" : "inactive");
	power_last_steps();
	power_charge_end();
	dark();
	hal_log(HAL_LOG_INFO,
	        "power: restart: SCU reset as the stock's (PM_WADOG low >= 600 ms, caches and MMU off, "
	        "flash async, clocks on the oscillator)");
	platform_console_drain(RESTART_DRAIN_MS);
	/* The radio is off by now. If that failed, its last window would go on in every frame until the reset. */
	hal_irq_save();
	hal_tpu_crash_stop();
	/* The stocks reset from 104 MHz: the memory bus back from its 208 MHz setup too. */
	hal_clock_run(HAL_CLOCK_104M);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	hal_scu_reset();
}
#endif

int pmic_crash_beep(void) {
	return hal_pmic_crash_beep(false);
}
