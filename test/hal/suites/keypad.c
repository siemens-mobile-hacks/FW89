/* SPDX-License-Identifier: MIT */
/*
 * hal/keypad (doc/hw/keypad.md facts 1-10): the stock setup, decoding every key of the board's
 * table from synthetic scans, and a live key to ground made by driving KP_IN1 low in manual
 * mode (the bsp's unit/keypad/scan.c "manual output low reaches the keypad input"). The
 * emulator holds END for the first seconds (the ONLINE startup), so END may be down here.
 */
#include <stdbool.h>
#include <stdint.h>

#include <pmb887x.h>
#include <board.h>
#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <hal/stm.h>

#include "../tap.h"

#define ROW         GPIO_KP_IN1
#define ROW_BIT     1u
#define GND         10 /* the board tables' ground line */
#define DEBOUNCE_US 20000u
#define WAIT_US     300000u
#define PINS        (GPIO_KP_OUT3 + 1)

static volatile uint32_t calls;
static volatile hal_keypad_keys_t last_keys;
static volatile uint32_t last_us;

static void handler(const struct hal_keypad_scan *scan, void *arg) {
	(void)arg;
	last_keys = hal_keypad_decode(scan);
	last_us = hal_stm_us();
	calls++;
}

static bool wait_for(hal_keypad_keys_t mask, hal_keypad_keys_t want) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start < WAIT_US) {
		if (calls && (last_keys & mask) == want)
			return true;
	}
	return false;
}

/* The scan that shows input row pressed in scan column col; col GND: in every column. */
static struct hal_keypad_scan scan_with(unsigned int row, unsigned int col) {
	struct hal_keypad_scan s = {.port = {UINT32_MAX, UINT32_MAX, UINT32_MAX}, .ground = 0};

	for (unsigned int c = 0; c < 9; c++) {
		if (col == GND || c == col)
			s.port[c / 4] &= ~(1u << (row + (c % 4) * 8));
	}
	return s;
}

static unsigned int column_of(uint8_t pin) {
	if (pin == FW89_KP_PIN_GND)
		return GND;
	return pin <= GPIO_KP_IN6 ? 7 - (pin - GPIO_KP_IN4) : pin - GPIO_KP_OUT0;
}

static void test_decode(void) {
	struct hal_keypad_scan idle = {.port = {UINT32_MAX, UINT32_MAX, UINT32_MAX}, .ground = 0};
	unsigned int bad = 0;

	tap_ok(hal_keypad_decode(&idle) == 0, "decode: an idle scan has no keys");
	for (unsigned int i = 0; i < fw89_board()->key_count; i++) {
		const struct fw89_board_key *k = &fw89_board()->keys[i];
		struct hal_keypad_scan s = scan_with(
		        fw89_board()->kp_out[k->out] - GPIO_KP_IN0, column_of(fw89_board()->kp_in[k->in]));
		if (hal_keypad_decode(&s) != HAL_KEYPAD_KEY(k->key)) {
			tap_diag("key %u at [%u,%u] decodes as %08lx", k->key, k->out, k->in,
			        (unsigned long)hal_keypad_decode(&s));
			bad++;
		}
	}
	tap_eq_u32("decode: each key of the board's table alone", 0, bad);

	struct hal_keypad_scan end = scan_with(fw89_board()->end_gpio, GND);
	tap_ok(hal_keypad_decode(&end) == HAL_KEYPAD_KEY(fw89_board()->end_key),
	        "decode: END alone, not the matrix keys on its input");

	struct hal_keypad_scan two = scan_with(1, 0);
	struct hal_keypad_scan nav = scan_with(0, 3);
	for (unsigned int i = 0; i < HAL_KEYPAD_PORTS; i++)
		two.port[i] &= nav.port[i];
	tap_ok(hal_keypad_decode(&two) ==
	                (HAL_KEYPAD_KEY(FW89_KEY_NUM1) | HAL_KEYPAD_KEY(FW89_KEY_NAV_UP)),
	        "decode: two keys at once");
}

HALTEST_SUITE(keypad) {
	uint32_t saved[PINS];

	for (unsigned int p = 0; p < PINS; p++)
		saved[p] = hal_gpio_get_config(p);

	test_decode();

	calls = 0;
	tap_ok(hal_keypad_init(handler, 0) == 0, "init");
	tap_eq_u32("KEYPAD_CON as the stock firmware sets it", 0x0101, KEYPAD_CON);
	tap_eq_u32("KP_IN1 row config", 0xA001, GPIO_PIN(GPIO_KP_IN1) & ~GPIO_DATA);
	tap_eq_u32("KP_IN0 (END) row config", 0xA001, GPIO_PIN(GPIO_KP_IN0) & ~GPIO_DATA);
	tap_eq_u32("KP_OUT0 column config", 0x1010, GPIO_PIN(GPIO_KP_OUT0) & ~GPIO_DATA);
	tap_eq_u32("KP_IN5 as column 6", 0x1020, GPIO_PIN(GPIO_KP_IN5) & ~GPIO_DATA);
	tap_eq_u32("press interrupt enabled", MOD_SRC_SRE, KEYPAD_INT0_SRC & MOD_SRC_SRE);
	tap_eq_u32("release interrupt enabled", MOD_SRC_SRE, KEYPAD_INT3_SRC & MOD_SRC_SRE);
	tap_eq_u32("repeat interrupt off", 0, KEYPAD_INT2_SRC & MOD_SRC_SRE);

	/* Let the scan of whatever is held at start (END) arrive, then compare. */
	hal_msleep(100);
	struct hal_keypad_scan now;
	hal_keypad_read(&now);
	bool end_scan = hal_keypad_decode(&now) & HAL_KEYPAD_KEY(fw89_board()->end_key);
	bool end_pin = hal_keypad_end_held();
	tap_diag("END is %s", end_pin ? "held (startup scenario)" : "released");
	tap_ok(end_scan == end_pin, "END level read from KP_IN0 agrees with the scan");
	tap_eq_u32("reading END restores KP_IN0", 0xA001, GPIO_PIN(GPIO_KP_IN0) & ~GPIO_DATA);

	hal_keypad_keys_t side = 0;
	for (unsigned int i = 0; i < fw89_board()->key_count; i++) {
		const struct fw89_board_key *k = &fw89_board()->keys[i];
		if (fw89_board()->kp_in[k->in] == FW89_KP_PIN_GND && fw89_board()->kp_out[k->out] == ROW)
			side = HAL_KEYPAD_KEY(k->key);
	}
	const hal_keypad_keys_t mask = ~HAL_KEYPAD_KEY(fw89_board()->end_key);

	/* Reading END moved KP_IN0, and a scan already debouncing comes at its own time: the press
	 * below starts on a quiet keypad, so its report waits the whole debounce. */
	hal_msleep(2 * DEBOUNCE_US / 1000);
	calls = 0;
	uint32_t t0 = hal_stm_us();
	hal_gpio_config(ROW, HAL_GPIO_IN_ALT(0) | HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	tap_ok(wait_for(mask, side), "KP_IN1 to ground: the side key on it is reported");
	tap_ok(last_us - t0 >= DEBOUNCE_US, "after the 20 ms debounce (%lu us)",
	        (unsigned long)(last_us - t0));
	tap_eq_u32("PORT2 shows it in column 8", 0, KEYPAD_PORT(2) & (1u << ROW_BIT));

	calls = 0;
	hal_gpio_config(ROW, 0xA001);
	tap_ok(wait_for(mask, 0), "KP_IN1 released: reported without it");

	hal_keypad_shutdown();
	tap_eq_u32("shutdown masks the press interrupt", 0, KEYPAD_INT0_SRC & MOD_SRC_SRE);
	for (unsigned int p = 0; p < PINS; p++)
		hal_gpio_config(p, saved[p]);
}
