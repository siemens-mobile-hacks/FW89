/* SPDX-License-Identifier: MIT */
/* The UI has stopped drawing and synced the filesystems. See doc/hw/pmic-stock-writes.md. */
#include <errno.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sgold.h>
#include <platform/display.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>

#define FREEZE_MS 5000u

/* As power.c's: a cut inside an erase leaves a block half erased (doc/hw/nor-flash.md). */
static void stop_flash_writes(void) {
	int waited = flashmap_freeze(FREEZE_MS);
	if (waited < 0)
		hal_log(HAL_LOG_ERR, "power: a flash operation still running after %u ms", FREEZE_MS);
	else
		hal_log(HAL_LOG_INFO, "power: flash writes stopped (waited %d ms)", waited);
}

void power_off(void) {
#ifndef FW89_RAMBOOT
	power_charge_end();
#endif
	stop_flash_writes();
	hal_log(HAL_LOG_INFO, "power: off");
#ifndef FW89_S66_RAM_LIGHT
	display_backlight_set(0);
#endif
	/* As the stocks do, so the panel doesn't fade out with its last picture as the supply drops. */
	int ret = display_off();
	if (ret == -EIO)
		hal_log(HAL_LOG_WARN, "power: display off %d", ret);
	rtc_alarm_going_off();
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	if (hal_sgold_power_off())
		hal_log(HAL_LOG_INFO, "power: power-off requested");
	else
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed");
	/* If the PMIC ignores POWER, let its watchdog expire (WDT_TIME 3 s). */
	watchdog_shutdown();
	for (;;)
		hal_msleep(1000);
}
