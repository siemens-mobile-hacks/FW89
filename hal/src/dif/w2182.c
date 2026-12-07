/* SPDX-License-Identifier: MIT */
/*
 * The S75's display path: the panel sits behind an ATI W2182 (doc/hw/board-s75.md facts 23-31)
 * that has to be powered (MM_EN), out of reset (DIF_RESET = CLKOUT2) and in bypass
 * (DIF_BYPASS = CIF_HSYNC) before DIF traffic reaches the panel. The levels and delays follow
 * the stock S75 firmware (doc/hw/display.md, "S75: W2182"); the W2182 register set-up the stock
 * firmware does through the MMICIF in between is not reproduced. Hardware-unverified: the
 * emulator has no W2182 (doc/emu-gaps/2026-12-06-s75-w2182-missing.md).
 *
 * RAM boot leaves the W2182 unpowered: its GPIO3 is the flash LED's enable (LED_FL_EN), and
 * without the stock's register set-up a powered W2182 left it on (doc/hw/board-s75.md facts 45-47).
 */
#include <errno.h>

#include <board.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "dif-internal.h"

#define PIN_DIF_BYPASS GPIO_CIF_HSYNC
#define PIN_DIF_RESET  GPIO_CLKOUT2

#define OUT_LOW  (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW)
#define OUT_HIGH (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH)

int hal_dif_w2182_bypass(void) {
#if defined(FW89_BOARD_S75) && defined(FW89_RAMBOOT)
	hal_log(HAL_LOG_ERR, "dif: W2182 left unpowered: without its set-up the flash LED turns on");
	return -ENODEV;
#elif defined(FW89_BOARD_S75)
	GPIO_PIN(PIN_DIF_RESET) = OUT_LOW;
	GPIO_PIN(FW89_GPIO_MM_EN) = OUT_LOW;
	GPIO_PIN(PIN_DIF_BYPASS) = OUT_LOW;
	GPIO_PIN(FW89_GPIO_MM_EN) = OUT_HIGH;
	hal_msleep(16);
	GPIO_PIN(PIN_DIF_RESET) = OUT_HIGH;
	hal_msleep(70);
	GPIO_PIN(PIN_DIF_BYPASS) = OUT_HIGH;
	return 0;
#else
	return 0;
#endif
}
