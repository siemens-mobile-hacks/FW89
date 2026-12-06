/* SPDX-License-Identifier: MIT */
/*
 * Headset detection from the accessory lines (doc/hw/accessory.md fact 4): with AC_TX high,
 * EL71: CTS 1, RTS 0, DCD 1 is a headset or music cable and nothing else.
 * S75: RX 1, CTS 1, RTS 0, DCD 1 is the stereo headset, RX 1, CTS 0, RTS 1, DCD 0 the mono one.
 * "None" is EL71 RX 0, CTS 0, RTS 1, DCD 1 and S75 RX 0, CTS 1, RTS 1, DCD 1.
 */
#include <stdbool.h>

#include <board.h>
#include <hal/gpio.h>
#include <platform/accessory.h>

#define IN (HAL_GPIO_MANUAL | HAL_GPIO_ENAQ)

void accessory_init(void) {
	hal_gpio_config(FW89_GPIO_AC_CTS, IN);
	hal_gpio_config(FW89_GPIO_AC_RTS, IN);
	hal_gpio_config(FW89_GPIO_AC_DCD, IN);
}

uint32_t accessory_lines(void) {
	return (hal_gpio_read(FW89_GPIO_AC_RX) ? ACCESSORY_RX : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_CTS) ? ACCESSORY_CTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_RTS) ? ACCESSORY_RTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_DCD) ? ACCESSORY_DCD : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_TX) ? ACCESSORY_TX : 0);
}

enum accessory_kind accessory_detect(void) {
	uint32_t l = accessory_lines() & ~ACCESSORY_TX;

#ifdef FW89_BOARD_S75
	if (l == (ACCESSORY_RX | ACCESSORY_CTS | ACCESSORY_DCD) || l == (ACCESSORY_RX | ACCESSORY_RTS))
		return ACCESSORY_HEADSET;
	if (l == (ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD))
		return ACCESSORY_NONE;
#else
	if ((l & (ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD)) == (ACCESSORY_CTS | ACCESSORY_DCD))
		return ACCESSORY_HEADSET;
	if (l == (ACCESSORY_RTS | ACCESSORY_DCD))
		return ACCESSORY_NONE;
#endif
	return ACCESSORY_OTHER;
}
