/* SPDX-License-Identifier: MIT */
#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/flashmap.h>
#include <platform/watchdog.h>

#include "going_off.h"

/* Longer than one block erase. */
#define FREEZE_MS 5000u
/* For an emulator on a loaded host, where the UART's interrupts come late. */
#define LINES_MS 2000u

void power_stop_flash_writes(void) {
	int waited = flashmap_freeze(FREEZE_MS);
	if (waited < 0)
		hal_log(HAL_LOG_ERR, "power: a flash operation still running after %u ms", FREEZE_MS);
	else
		hal_log(HAL_LOG_INFO, "power: flash writes stopped (waited %d ms)", waited);
}

void power_last_steps(void) {
	(void)platform_console_drain(LINES_MS);
	hal_pmic_wdt_serve();
	watchdog_shutdown();
}
