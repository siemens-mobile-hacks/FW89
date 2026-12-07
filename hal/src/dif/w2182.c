/* SPDX-License-Identifier: MIT */
/*
 * The S75's display path: the panel sits behind an ATI W2182 (doc/hw/board-s75.md facts 23-31),
 * whose GPIO3 is also the camera flash LED's enable (LED_FL_EN, facts 45-47). Before the display
 * starts, hal/w2182 powers the chip, sets up its GPIO block and reads GPIO3 back as an output
 * driven low (doc/hw/w2182.md); only then may the backlight boost start (D46, hal/light). If that
 * fails the chip is powered down again.
 *
 * With the flash LED held off, DIF_BYPASS (GPIO 87) stays low, the level the stock keeps while
 * it uses the chip (doc/hw/w2182.md fact 16). The chip's own display set-up isn't reproduced yet,
 * so on hardware the DIF's traffic probably doesn't reach the panel. Without a held-off chip
 * RAM boot has no display; flash builds go on with the DIF as the stock does when its id read
 * fails (doc/hw/display.md fact 30), with the chip unpowered and no backlight.
 */
#include <errno.h>

#include <board.h>
#include <hal/os.h>
#include <hal/w2182.h>

#include "dif-internal.h"

int hal_dif_w2182_start(void) {
#ifdef FW89_BOARD_S75
	struct hal_w2182_report r;

	if (hal_w2182_hold_flash_off(&r) == 0) {
		hal_log(HAL_LOG_INFO,
		        "w2182: id 0x%08lx, flash LED held off (0x41C = 0x%08lx, 0x420 = 0x%08lx)",
		        (unsigned long)r.id, (unsigned long)r.gpio_0_15, (unsigned long)r.gpio_16_31);
		return 0;
	}
	hal_log(HAL_LOG_ERR,
	        "w2182: flash LED not held off (power-up %d, id 0x%08lx, GPIO set-up %d, "
	        "0x41C = 0x%08lx): powered down, no backlight",
	        r.power_up, (unsigned long)r.id, r.gpio, (unsigned long)r.gpio_0_15);
#ifdef FW89_RAMBOOT
	hal_log(HAL_LOG_ERR, "dif: no display without the W2182");
	return -ENODEV;
#endif
#endif
	return 0;
}
