/* SPDX-License-Identifier: MIT */
/* The USB cable on the SGOLD phones' connector (doc/hw/usb.md, "SGOLD phones"). */
#include <board.h>
#include <hal/gpio.h>
#include <platform/accessory.h>

uint32_t accessory_lines(void) {
	return (hal_gpio_read(FW89_GPIO_AC_RX) ? ACCESSORY_RX : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_TX) ? ACCESSORY_TX : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_CTS) ? ACCESSORY_CTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_RTS) ? ACCESSORY_RTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_DCD) ? ACCESSORY_DCD : 0);
}

enum accessory_kind accessory_detect(void) {
	const uint32_t idle = ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD;
	return (accessory_lines() & (idle | ACCESSORY_RX)) == idle ? ACCESSORY_NONE : ACCESSORY_OTHER;
}

/* The stocks' code 77: every line low while AC_TX is high (CX75v25 A0BA6064, S66v34 A0C8A0CC). They
 * decide by it alone, as the S75's does. */
enum accessory_usb_path accessory_usb_sample(void) {
	return accessory_lines() & (ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD | ACCESSORY_RX)
	               ? ACCESSORY_USB_WAIT
	               : ACCESSORY_USB_CANDIDATE;
}

bool accessory_usb_confirm(void) {
	return true;
}

void accessory_usb_session(bool on) {
	(void)on;
}
