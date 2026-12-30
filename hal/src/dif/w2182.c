/* SPDX-License-Identifier: MIT */
/*
 * The S75's display path: the panel sits behind an ATI W2182 (doc/hw/board-s75.md facts 23-31),
 * whose GPIO3 is also the camera flash LED's enable (LED_FL_EN, facts 45-47). Before the display
 * starts, hal/w2182 powers the chip, sets up its GPIO block and reads GPIO3 back as an output
 * driven low (doc/hw/w2182.md); only then may the backlight boost start (D46, hal/light). If that
 * fails the chip is powered down again.
 *
 * Then the stock's way to the panel (doc/hw/w2182.md facts 37-48): the panel strap read through
 * the chip, the panel's reset released by the chip, the stock's display port registers, the rest
 * of its first session without the clock registers and 0x7C0 (the set the owner's S75 showed a
 * picture with, fact 48), and the pin bypass (DIF_BYPASS high, CLK32 off), in which the DIF's
 * cycles pass the chip to the panel. With the SSD1286 the v47 trace stays in pin bypass for
 * frames. The v40 trace with the PCF8882 uses the chip's display engine between panel sessions
 * (doc/hw/s75-s68-panels.md). FW89 writes every panel's frames through the DIF. Without a held-off
 * chip RAM boot has no display; flash builds go on with the DIF as the stock does when its id
 * read fails (doc/hw/display.md fact 30), with the chip unpowered and no backlight.
 */
#include <errno.h>
#include <stddef.h>

#include <board.h>
#include <hal/os.h>
#include <hal/w2182.h>

#include "dif-internal.h"

#if FW89_IMAGE_HAS_W2182
static const char *const panel_names[] = {"unknown", "ssd1286", "lr38826a", "pcf8882"};
static int panel_type = -ENODEV;

static int chip_path(void) {
	struct hal_w2182_report r;
	struct hal_w2182_panel p = {0};

	if (hal_w2182_hold_flash_off(&r) < 0) {
		hal_log(HAL_LOG_ERR,
		        "w2182: flash LED not held off (power-up %d, id 0x%08lx, GPIO set-up %d, "
		        "0x41C = 0x%08lx): powered down, no backlight",
		        r.power_up, (unsigned long)r.id, r.gpio, (unsigned long)r.gpio_0_15);
		return -ENODEV;
	}
	hal_log(HAL_LOG_INFO,
	        "w2182: id 0x%08lx, flash LED held off (0x41C = 0x%08lx, 0x420 = 0x%08lx)",
	        (unsigned long)r.id, (unsigned long)r.gpio_0_15, (unsigned long)r.gpio_16_31);

	int ret = hal_w2182_panel_detect(&p);
	if (ret == 0)
		ret = hal_w2182_panel_reset_release();
	static const enum hal_w2182_stage stages[] = {
	        HAL_W2182_STAGE_PORT, HAL_W2182_STAGE_SETUP, HAL_W2182_STAGE_7C0};
	for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]) && ret == 0; i++)
		ret = hal_w2182_stage(stages[i]);
	/* The stock's I2S routing (doc/hw/w2182.md fact 66); without it the speaker stays silent. */
	const int route = ret == 0 ? hal_w2182_stage(HAL_W2182_STAGE_ROUTE) : 0;
	if (route < 0)
		hal_log(HAL_LOG_ERR, "w2182: I2S routing %d: no sound", route);
	if (ret == 0)
		ret = hal_w2182_bypass(true);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "w2182: panel set-up %d (0x41C = 0x%08lx): powered down, no backlight",
		        ret, (unsigned long)p.gpio_0_15);
		hal_w2182_power_down();
		return -ENODEV;
	}
	panel_type = p.type;
	hal_log(HAL_LOG_INFO,
	        "w2182: panel strap a %u b %u (0x490 = 0x%08lx, 0x%08lx): %s; pin bypass on", p.a, p.b,
	        (unsigned long)p.raw_a, (unsigned long)p.raw_b, panel_names[p.type + 1]);
	return 0;
}
#endif

int hal_dif_w2182_start(void) {
#if FW89_IMAGE_HAS_W2182
	if (!fw89_board()->w2182 || chip_path() == 0)
		return 0;
#ifdef FW89_RAMBOOT
	hal_log(HAL_LOG_ERR, "dif: no display without the W2182");
	return -ENODEV;
#endif
#endif
	return 0;
}

int hal_dif_w2182_panel_strap(void) {
#if FW89_IMAGE_HAS_W2182
	/* The bits hal_dif_panel_strap() would read on a phone without the chip for the same panel. */
	static const int bits[] = {1, 7, 2, 4};

	if (panel_type != -ENODEV && hal_w2182_bypassed())
		return bits[panel_type + 1];
#endif
	return -ENODEV;
}
