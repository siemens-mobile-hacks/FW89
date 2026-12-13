/* SPDX-License-Identifier: MIT */
/* The UI has stopped drawing and synced the filesystems. See doc/hw/pmic-stock-writes.md. */
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/display.h>
#include <platform/power.h>

void power_off(void) {
	hal_log(HAL_LOG_INFO, "power: off");
	display_backlight_set(0);
	if (hal_s66_power_off())
		hal_log(HAL_LOG_INFO, "power: S66 power-off requested");
	else
		hal_log(HAL_LOG_ERR, "power: S66 PMIC switch-off request failed");
	for (;;)
		hal_msleep(1000);
}
