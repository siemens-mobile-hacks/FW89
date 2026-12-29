/* SPDX-License-Identifier: MIT */
/*
 * Keys to ground on an SGOLD keypad caught halfway (doc/hw/keypad.md fact 28): the SL65's right
 * softkey is on the row of push-to-talk and the volume keys, which its release must not press.
 */
#include <string.h>

#include <board.h>
#define FW89_REGS_PMB8875
#include <pmb887x.h>

#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>

#include "../../lib/check.h"

#define KEY(k) HAL_KEYPAD_KEY(FW89_KEY_##k)

static uint32_t port[HAL_KEYPAD_PORTS], other;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	for (unsigned int i = 0; i < HAL_KEYPAD_PORTS; i++)
		if (addr == KEYPAD_BASE + 0x18 + 4 * i)
			return &port[i];
	return &other;
}

int hal_irq_attach(int irq, hal_irq_handler_t fn, void *arg) {
	(void)irq, (void)fn, (void)arg;
	return 0;
}
int hal_irq_set_prio(int irq, int prio) {
	(void)irq, (void)prio;
	return 0;
}
void hal_irq_enable(int irq) {
	(void)irq;
}
void hal_irq_disable(int irq) {
	(void)irq;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}
void hal_gpio_config(unsigned int pin, uint32_t config) {
	(void)pin, (void)config;
}
uint32_t hal_gpio_get_config(unsigned int pin) {
	(void)pin;
	return 0;
}
bool hal_gpio_read(unsigned int pin) {
	(void)pin;
	return true;
}

/* A scan with these rows low in columns 0-3 (a byte each) and in column 8. */
static hal_keypad_keys_t scan(uint32_t matrix, uint8_t ground) {
	struct hal_keypad_scan s;

	port[0] = ~matrix;
	port[1] = ~(0x01010101u * ground);
	port[2] = ~(uint32_t)ground;
	hal_keypad_read(&s);
	return hal_keypad_decode(&s);
}

int main(void) {
	const uint8_t row4 = 1 << 4;

	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++)
		if (!strcmp(fw89_boards[i].name, "sl65"))
			fw89_board_set(&fw89_boards[i]);
	CHECK_STR(fw89_board()->name, "sl65");

	/* the right softkey, down and up */
	CHECK(scan(0, 0) == 0);
	CHECK(scan(0x10101010, row4) == KEY(SOFT_RIGHT));
	/* column 8 first: not push-to-talk ([4,2]) and volume up ([4,0]) */
	CHECK(scan(0x00100010, 0) == 0);
	CHECK(scan(0x00100000, 0) == 0);
	CHECK(scan(0, 0) == 0);

	/* the same keys by themselves */
	CHECK(scan(0x00100000, 0) == KEY(PTT));
	CHECK(scan(0x00100010, 0) == (KEY(PTT) | KEY(VOLUME_UP)));
	CHECK(scan(0, 0) == 0);

	/* another row's key while the softkey is held, and after */
	CHECK(scan(0x10101010 | 1 << 11, row4) == (KEY(SOFT_RIGHT) | KEY(NUM2)));
	CHECK(scan(0x00100000 | 1 << 11, 0) == KEY(NUM2));
	CHECK(scan(1 << 11, 0) == KEY(NUM2));
	CHECK(scan(1 << 11 | 0x10, 0) == (KEY(NUM2) | KEY(VOLUME_UP)));
	return check_result("keypad_ground");
}
