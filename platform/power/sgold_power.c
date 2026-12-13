/* SPDX-License-Identifier: MIT */
/* The UI has stopped drawing and synced the filesystems. See doc/hw/pmic-stock-writes.md. */
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/display.h>
#include <platform/power.h>
#include <platform/watchdog.h>

void power_off(void) {
	hal_log(HAL_LOG_INFO, "power: off");
#ifndef FW89_S66_RAM_LIGHT
	display_backlight_set(0);
#endif
	if (hal_s66_power_off())
		hal_log(HAL_LOG_INFO, "power: S66 power-off requested");
	else
		hal_log(HAL_LOG_ERR, "power: S66 PMIC switch-off request failed");
#ifdef FW89_S66_RAM_LIGHT
	/* If the PMIC ignores POWER, let its normal watchdog expire. */
	watchdog_shutdown();
#endif
	for (;;)
		hal_msleep(1000);
}
