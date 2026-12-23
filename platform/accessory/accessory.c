/* SPDX-License-Identifier: MIT */
/*
 * Accessory detection from the connector lines' codes (doc/hw/accessory.md facts 2-4). A code
 * gives each of AC_RX, AC_CTS, AC_RTS and AC_DCD as 0, 1 or "follows AC_TX"; the lines are
 * matched with AC_TX's level as read, since the console UART owns AC_TX (idle high). A reading
 * that matches codes of different kinds is ACCESSORY_OTHER.
 */
#include <stdbool.h>
#include <stddef.h>

#include <board.h>
#include <hal/gpio.h>
#include <platform/accessory.h>

#define IN (HAL_GPIO_MANUAL | HAL_GPIO_ENAQ)

enum {
	L0,
	L1,
	TX
};

struct code {
	uint8_t rx, cts, rts, dcd;
	uint8_t kind;
	bool uart; /* a UART peer: platform/accessory.h's accessory_uart_peer() */
};

static const struct code codes_s75[] = {
        {L0, L1, L1, L1, ACCESSORY_NONE, false},
        {L1, L0, L0, L0, ACCESSORY_OTHER, true}, /* data cable */
        {L0, L0, L0, L0, ACCESSORY_OTHER, true}, /* USB cable */
        {L1, L1, L1, L1, ACCESSORY_OTHER, true}, /* boot box */
        {L0, L1, L0, TX, ACCESSORY_OTHER, false},   /* desktop charger */
        {L0, TX, L1, L0, ACCESSORY_OTHER, false},   /* TTY */
        {TX, L1, L0, L0, ACCESSORY_OTHER, false},   /* TTY (x55) */
        {L0, L1, L1, L0, ACCESSORY_OTHER, false},   /* music set */
        {TX, L0, TX, L0, ACCESSORY_HEADSET, false}, /* mono headset */
        {TX, L1, L0, TX, ACCESSORY_HEADSET, false}, /* stereo headset */
        {L1, L1, L1, L0, ACCESSORY_OTHER, false},   /* ATC device */
        {L0, L1, L0, L1, ACCESSORY_OTHER, false},   /* A2I device */
};

static const struct code codes_other[] = {
        {L0, L0, L1, L1, ACCESSORY_NONE, false},
        {L1, L0, L0, L0, ACCESSORY_OTHER, true}, /* data cable */
        {TX, L0, L0, L0, ACCESSORY_OTHER, true}, /* USB cable */
        {L1, L0, L1, L1, ACCESSORY_OTHER, true}, /* boot box */
        {L0, L0, L0, TX, ACCESSORY_OTHER, false},   /* TTY */
        {TX, TX, L0, TX, ACCESSORY_HEADSET, false}, /* music cable */
        {TX, TX, L0, L1, ACCESSORY_HEADSET, false}, /* mono headset */
        {L0, TX, L0, L1, ACCESSORY_HEADSET, false}, /* stereo headset */
        {L1, L1, L1, L0, ACCESSORY_OTHER, false},   /* ATC device */
};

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

static bool level(uint8_t want, bool tx) {
	return want == TX ? tx : want == L1;
}

static bool matches(const struct code *c, uint32_t l) {
	bool tx = l & ACCESSORY_TX;

	return level(c->rx, tx) == !!(l & ACCESSORY_RX) && level(c->cts, tx) == !!(l & ACCESSORY_CTS) &&
	       level(c->rts, tx) == !!(l & ACCESSORY_RTS) && level(c->dcd, tx) == !!(l & ACCESSORY_DCD);
}

enum accessory_usb_path accessory_usb_sample(void) {
	if (!fw89_board_is(FW89_PHONE_S75))
		return ACCESSORY_USB_DEDICATED;
	/* S75v47 code 77 at A032CBB8. The UART still owns TX. */
	uint32_t inputs = ACCESSORY_RX | ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD;
	return (accessory_lines() & inputs) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_CANDIDATE;
}

bool accessory_uart_peer(void) {
	uint32_t l = accessory_lines();
	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	const struct code *codes = s75 ? codes_s75 : codes_other;
	const size_t n = s75 ? sizeof(codes_s75) / sizeof(codes_s75[0])
	                     : sizeof(codes_other) / sizeof(codes_other[0]);

	for (size_t i = 0; i < n; i++)
		if (codes[i].uart && matches(&codes[i], l))
			return true;
	return false;
}

enum accessory_kind accessory_detect(void) {
	uint32_t l = accessory_lines();
	int kind = -1;

	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	const struct code *codes = s75 ? codes_s75 : codes_other;
	const size_t n = s75 ? sizeof(codes_s75) / sizeof(codes_s75[0])
	                     : sizeof(codes_other) / sizeof(codes_other[0]);

	for (size_t i = 0; i < n; i++) {
		const struct code *c = &codes[i];

		if (!matches(c, l))
			continue;
		if (kind >= 0 && kind != c->kind)
			return ACCESSORY_OTHER;
		kind = c->kind;
	}
	return kind < 0 ? ACCESSORY_OTHER : (enum accessory_kind)kind;
}
