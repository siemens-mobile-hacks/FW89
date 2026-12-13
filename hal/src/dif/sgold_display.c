/* SPDX-License-Identifier: MIT */
/* PMB8875 serial DIF, S1D13716 passthrough, LR38826 (doc/hw/sgold-s66-peripherals.md). */
#define FW89_REGS_PMB8875
#include <pmb887x.h>
#include <hal/sgold.h>
#include <hal/stm.h>

enum {
	CLOCK = 23,
	DATA = 24,
	RS = 25,
	LCD_CS = 26,
	BRIDGE_RESET = 27,
	PANEL_RESET = 52,
	BRIDGE_CS = 54,
	PANEL_CS = 55,
	INPUT = 63,
	LOW = 0x500,
	HIGH = 0x700,
	SERIAL = 0x210,
	WIDTH = 132,
	HEIGHT = 176
};

static void delay_us(unsigned us) {
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < us)
		;
}

static bool send_word(uint16_t word) {
	DIF_TB = word;
	if (DIF_CON & DIF_CON_BSY) {
		uint32_t start = hal_stm_us();
		while (DIF_CON & DIF_CON_BSY)
			if (hal_stm_us() - start >= 2000)
				return false;
	}
	return true;
}

static bool bridge_word(bool data, uint16_t word) {
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	bool ok = send_word(word);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

static bool command(uint16_t word) {
	GPIO_PIN(LCD_CS) = HIGH;
	delay_us(1);
	GPIO_PIN(LCD_CS) = LOW;
	return send_word(word);
}

static bool window(unsigned x, unsigned y, unsigned w, unsigned h) {
	GPIO_PIN(RS) = HIGH;
	return command(0xef90) && command(0x0900 | (x + w - 1)) && command(0x0800 | x) &&
	       command(0x0b00 | (y + h - 1)) && command(0x0a00 | y) && command(0x0500) &&
	       command(0x0600 | x) && command(0x0700 | y);
}

bool hal_sgold_display_init(void) {
	GPIO_PIN(PANEL_RESET) = LOW;
	GPIO_PIN(PANEL_CS) = LOW;
	GPIO_PIN(BRIDGE_RESET) = LOW;
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(INPUT) = 2;
	GPIO_PIN(CLOCK) = SERIAL;
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DATA) = SERIAL;
	GPIO_PIN(RS) = HIGH;
	GPIO_PIN(LCD_CS) = HIGH;
	DIF_CLC = 0x100;
	DIF_CON = 0x8000;
	DIF_LCD_UNK9C = 0;
	DIF_TXFCON = 0x101;
	DIF_SYNC_CONFIG = 0;
	DIF_PBCCON = 0;
	GPIO_PIN(INPUT) = 0x204;
	DIF_CON = 0;
	DIF_BR = 1;
	DIF_CON = 0xf4030;
	DIF_CON = 0xfc030;

	delay_us(260);
	GPIO_PIN(BRIDGE_RESET) = HIGH;
	delay_us(16);
	GPIO_PIN(BRIDGE_RESET) = LOW;
	delay_us(260);
	GPIO_PIN(BRIDGE_RESET) = HIGH;
	GPIO_PIN(PANEL_CS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	if (!bridge_word(false, 0) || !bridge_word(true, 0x14) || !bridge_word(true, 0x1600))
		return false;
	GPIO_PIN(PANEL_CS) = LOW;
	delay_us(9000);
	GPIO_PIN(LCD_CS) = 0x300;
	GPIO_PIN(RS) = LOW;
	delay_us(19000);
	GPIO_PIN(RS) = HIGH;
	delay_us(19000);
	GPIO_PIN(DATA) = LOW;
	delay_us(19000);
	GPIO_PIN(DATA) = HIGH;
	delay_us(19000);
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DATA) = SERIAL;
	delay_us(24000);
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(33000);

	if (!command(0xfdfd) || !command(0xfdfd))
		return false;
	delay_us(24000);
	if (!command(0xef00) || !command(0xee04) || !command(0x1b04) ||
	        !command(0xfefe) || !command(0xfefe) || !command(0xef90) ||
	        !command(0x4a04) || !command(0x7f3f) || !command(0xee04) ||
	        !command(0x4306))
		return false;
	delay_us(10000);
	if (!window(0, 0, WIDTH, HEIGHT) || !command(0xef00) || !command(0xee0c) ||
	        !command(0xef90) || !command(0x0080) || !command(0xefb0) ||
	        !command(0x4902) || !command(0xef00) || !command(0x7f01))
		return false;
	static const struct {
		uint16_t command;
		unsigned wait_ms;
	} power[] = {{0xe181, 99}, {0xe202, 74}, {0xe276, 82}, {0xe183, 58}, {0x8001, 205}};
	for (unsigned i = 0; i < sizeof(power) / sizeof(power[0]); i++) {
		if (!command(power[i].command))
			return false;
		delay_us(power[i].wait_ms * 1000);
	}
	return command(0xef90) && command(0);
}

bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride) {
	if (!pixels || x >= WIDTH || y >= HEIGHT || !w || w > WIDTH - x || !h ||
	        h > HEIGHT - y || stride < w || !window(x, y, w, h))
		return false;
	GPIO_PIN(RS) = LOW;
	for (unsigned row = 0; row < h; row++)
		for (unsigned col = 0; col < w; col++)
			if (!send_word(pixels[row * stride + col])) {
				GPIO_PIN(LCD_CS) = HIGH;
				return false;
			}
	GPIO_PIN(LCD_CS) = HIGH;
	return true;
}
