/* SPDX-License-Identifier: MIT */
/* PMB8875 serial DIF, S1D13716 passthrough, LR38826 (doc/hw/sgold-s66-peripherals.md), and every
 * other panel the SGOLD stocks tell apart at start (doc/hw/sgold-small-panels.md). */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/clk32.h>
#include <hal/dif.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include "sgold_bridge.h"
#include "sgold_pixels.h"

enum {
	AAC_CS = 20,
	CLOCK = 23,
	DATA = 24,
	RS = 25,
	LCD_CS = 26,
	BRIDGE_RESET = 27,
	PANEL_RESET = 52,
	BRIDGE_CS = 54,
	PANEL_CS = 55,
	DISP_CS_18 = 58,
	OUTER_CS = 18, /* the CF75's outer display */
	INPUT = 63,
	LOW = 0x500,
	HIGH = 0x700,
	SERIAL = 0x210,
	WIDTH = 132,
	HEIGHT = 176
};

/* The panels' power-up waits are minimums: during hal_sgold_display_init() they sleep from 1 ms
 * on (at least as long), so that the storage mounting at the same time keeps the CPU. The
 * switch-off's waits stay busy, as before the PMIC's request. */
static bool init_sleeps;

static void delay_us(unsigned us) {
	if (init_sleeps && us >= 1000) {
		hal_msleep((us + 999) / 1000);
		return;
	}
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < us)
		;
}

/* The stock waits for BSY after every TB write. Most 16-bit transfers at BR=1 finish in a short poll,
 * without the timer that catches a stuck DIF. */
static inline __attribute__((always_inline)) bool send_word(uint16_t word) {
	DIF_TB = word;
	for (unsigned i = 0; i < 20; i++)
		if (!(DIF_CON & DIF_CON_BSY))
			return true;
	return sgold_dif_idle();
}

void sgold_bridge_select(bool data) {
	GPIO_PIN(BRIDGE_CS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
}

bool sgold_bridge_exchange(uint16_t out, uint16_t *in) {
	bool ok = send_word(out);
	if (in)
		*in = (uint16_t)DIF_RB;
	return ok;
}

void sgold_bridge_release(void) {
	GPIO_PIN(BRIDGE_CS) = HIGH;
}

void sgold_bridge_reset(void) {
	GPIO_PIN(BRIDGE_RESET) = LOW;
	delay_us(260);
	GPIO_PIN(BRIDGE_RESET) = HIGH;
}

static bool bridge_word(bool data, uint16_t word) {
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	bool ok = send_word(word);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

/* The panels by the stocks' type code. The phone's own is found at start (detect_*()); until then,
 * and when the straps answer nothing the stock knows, it is the board's usual one. */
static const struct hal_sgold_panel panels[] = {
        {0x2c, 132, 176, "lr38826"},
        {0x26, 132, 176, "code26"},
        {0x2d, 132, 176, "code2d"},
        {0x3d, 132, 176, "ssd1286"},
        {0x3c, 132, 176, "pcf8882"},
        {0x28, 130, 130, "lh15kah2"},
        {0x29, 130, 130, "code29"},
        {0x2f, 130, 130, "code2f"},
        {0x2a, 130, 130, "l2f50250"},
        {0x36, 128, 128, "code36"},
        {0x39, 128, 160, "s6b33b2"},
        {0x37, 128, 160, "code37"},
        /* The Sirius stocks' numbers for the same three controllers behind the S1D13732. */
        {0x30, 132, 176, "lr38826"},
        {0x31, 132, 176, "ssd1286"},
        {0x32, 132, 176, "pcf8882"},
};
static const struct hal_sgold_panel *panel;

static bool sirius(void) {
	return fw89_board()->bridge == FW89_BRIDGE_S1D13732;
}

static void set_panel(uint8_t code) {
	for (unsigned i = 0; i < sizeof(panels) / sizeof(panels[0]); i++)
		if (panels[i].code == code)
			panel = &panels[i];
}

static uint8_t board_code(void) {
	switch (fw89_board()->panel) {
	case FW89_PANEL_SSD1286:
		return sirius() ? 0x31 : 0x3d;
	case FW89_PANEL_PCF8882:
		return sirius() ? 0x32 : 0x3c;
	case FW89_PANEL_LH15KAH2:
		return 0x28;
	case FW89_PANEL_L2F50250:
		return 0x2a;
	case FW89_PANEL_S6B33B2:
		return 0x39;
	default:
		return sirius() ? 0x30 : 0x2c;
	}
}

const struct hal_sgold_panel *hal_sgold_panel(void) {
	if (!panel)
		set_panel(board_code());
	return panel;
}

static bool is(uint8_t code) {
	return hal_sgold_panel()->code == code;
}

/* EEFULL 5007 byte 0, the phone's contrast; each panel's register takes a constant minus it. */
static uint8_t contrast = 0x7f;

void hal_sgold_display_contrast(uint8_t value) {
	contrast = value;
}

/* The stocks move GPIO58 with GPIO26 at every select; the LR38826 is driven without it, except on
 * the CX70 (doc/hw/sgold-small-panels.md "132x176 panels"). */
static void lcd_select(bool on) {
	GPIO_PIN(LCD_CS) = on ? LOW : HIGH;
	if (!is(0x2c) || fw89_board_is(FW89_PHONE_CX70))
		GPIO_PIN(DISP_CS_18) = on ? LOW : HIGH;
}

static void deselect(void) {
	lcd_select(false);
}

static bool command(uint16_t word) {
	lcd_select(false);
	delay_us(1);
	lcd_select(true);
	return send_word(word);
}

static bool window(unsigned x, unsigned y, unsigned w, unsigned h) {
	GPIO_PIN(RS) = HIGH;
	return command(0xef90) && command(0x0900 | (x + w - 1)) && command(0x0800 | x) &&
	       command(0x0b00 | (y + h - 1)) && command(0x0a00 | y) && command(0x0500) &&
	       command(0x0600 | x) && command(0x0700 | y);
}

/* The later R65 boards configure the bridge in 8-bit mode. The LR38826
 * and RGB565 pixels use 16-bit mode. See doc/hw/sgold-r65-peripherals.md. */
static bool wide_mode;
/* What the DIF is set to: the width in CON doesn't read back. */
static uint32_t dif_con, dif_br;

static void dif_set(uint32_t con, uint32_t br) {
	dif_con = con;
	dif_br = br;
	DIF_CON = 0x4000;
	DIF_BR = br;
	DIF_CON = con & ~DIF_CON_EN;
	DIF_CON = con;
}

static void serial_mode(bool wide) {
	wide_mode = wide;
	dif_set(wide ? 0xfc030 : 0x7c030, sirius() ? 0 : 1); /* doc/hw/sgold-sirius.md */
}

#define TICKS(n) ((n) * 4615u)

static unsigned cs_level(void) {
	return (GPIO_PIN(LCD_CS) & GPIO_DATA) != 0;
}

/* What GPIO26 answers a while after a pin is driven. */
static unsigned cs_answer(unsigned pin, uint32_t level) {
	GPIO_PIN(pin) = level;
	delay_us(19000);
	return cs_level();
}

/* The LR38826 boards' panels, as every one of their stocks tells them apart: codes 26 and 2D are
 * below. */
static void detect_132x176(void) {
	GPIO_PIN(LCD_CS) = 0x300;
	unsigned rs_low = cs_answer(RS, LOW), rs_high = cs_answer(RS, HIGH);
	unsigned data_low = cs_answer(DATA, LOW), data_high = cs_answer(DATA, HIGH);
	set_panel(!data_low && data_high ? 0x2d : rs_low || rs_high ? 0x2c : 0x26);
	lcd_select(false);
	GPIO_PIN(DATA) = SERIAL;
	hal_log(HAL_LOG_INFO, "sgold: panel straps rs %u%u data %u%u: code %02X", rs_low, rs_high,
	        data_low, data_high, panel->code);
}

/* C75, ME75. The stock takes code 36 (128x128) and reports an error when neither answers. */
static void detect_c75(void) {
	GPIO_PIN(LCD_CS) = 0x300;
	GPIO_PIN(DATA) = LOW;
	delay_us(TICKS(10));
	unsigned low = cs_level(), high = 0;
	if (!low) {
		GPIO_PIN(DATA) = HIGH;
		delay_us(TICKS(10));
		high = cs_level();
	}
	if (high)
		set_panel(0x3c);
	GPIO_PIN(DATA) = SERIAL;
	GPIO_PIN(LCD_CS) = HIGH;
	hal_log(HAL_LOG_INFO, "sgold: panel strap data %u%u: code %02X", low, high, panel->code);
}

/* Code 26: bytes in the high half of 16-bit words, commands RS low, parameters and pixels RS high. */
#define CMD 0x100u
static bool code26_words(const uint16_t *words, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		GPIO_PIN(RS) = words[i] & CMD ? LOW : HIGH;
		if (!send_word((uint16_t)(words[i] << 8)))
			return false;
	}
	return true;
}
#define CODE26(...) code26_words((const uint16_t[]){__VA_ARGS__}, \
        sizeof((const uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t))

/* The gamma table (CB), the stock's 63 positions, black to white. */
static const uint16_t code26_curve[] = {
        0x11, 0x27, 0x3c, 0x4c, 0x5d, 0x6c, 0x78, 0x84, 0x90, 0x99,
        0xa2, 0xaa, 0xb2, 0xba, 0xc0, 0xc7, 0xcc, 0xd2, 0xd7, 0xdc,
        0xe0, 0xe4, 0xe8, 0xed, 0xf0, 0xf4, 0xf7, 0xfb, 0xfe, 0x101,
        0x103, 0x106, 0x109, 0x10b, 0x10e, 0x110, 0x113, 0x115, 0x117, 0x119,
        0x11c, 0x11e, 0x120, 0x122, 0x124, 0x126, 0x128, 0x12a, 0x12c, 0x12d,
        0x12f, 0x131, 0x133, 0x135, 0x137, 0x139, 0x13b, 0x13d, 0x13f, 0x142,
        0x144, 0x147, 0x15e};

static bool code26_gamma(void) {
	bool ok = CODE26(CMD | 0xcb);
	for (unsigned i = 0; i < sizeof(code26_curve) / sizeof(code26_curve[0]) && ok; i++) {
		ok = CODE26(code26_curve[i] & 0xff, code26_curve[i] >> 8);
	}
	return ok;
}

static bool code26_window(unsigned x, unsigned y, unsigned w, unsigned h) {
	lcd_select(false);
	lcd_select(true);
	bool ok = CODE26(CMD | 0x15, (uint16_t)(x + 8), 1, (uint16_t)(x + w - 1 + 8), 1);
	lcd_select(false);
	lcd_select(true);
	ok = ok && CODE26(CMD | 0x75, (uint16_t)y, (uint16_t)(y + h - 1));
	lcd_select(false);
	return ok;
}

static void code26_mode(void) {
	dif_set(0xfc050, 1);
}

static bool code26_init(void) {
	code26_mode();
	lcd_select(true);
	bool ok = CODE26(CMD | 0xbc, 0x2a, CMD | 0xca, 0x4c, 0x01, 0x53, 0x00, 0x02, 0xb4, 0xb0, 0x02,
	        0x00);
	ok = ok && code26_gamma();
	ok = ok && CODE26(CMD | 0xcc, 0x13, 0x23, 0x2d, 0x33, 0x38, 0x3c, 0x40, 0x43, 0x46, 0x48, 0x4a, 0x4c, 0x4e,
	        0x50, 0x64, CMD | 0xcd, 0x00, CMD | 0xd0, 0x00, CMD | 0x94);
	delay_us(TICKS(2));
	ok = ok && CODE26(CMD | 0x15, 0x08, 0x01, 0x8b, 0x01, CMD | 0x75, 0x00, 0xaf, CMD | 0xaa, 0x00,
	        0xaf, 0xaf, 0x03, CMD | 0xab, 0x00);
	lcd_select(false);
	lcd_select(true);
	ok = ok && CODE26(CMD | 0xaf);
	delay_us(TICKS(2));
	lcd_select(false);
	return ok;
}

/* Code 2D: 8-bit start bytes 74 (index) and 76 (data), then 16 bits; RS isn't used. */
static bool code2d_reg(uint8_t index, uint16_t value) {
	lcd_select(true);
	bool ok = send_word(0x74) && send_word(0) && send_word(index);
	lcd_select(false);
	lcd_select(true);
	ok = ok && send_word(0x76) && send_word(value >> 8) && send_word(value & 0xff);
	lcd_select(false);
	return ok;
}

struct code2d_step {
	uint8_t index, ticks; /* ticks: the wait before it */
	uint16_t value;
};

static bool code2d_steps(const struct code2d_step *step, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		if (step[i].ticks)
			delay_us(TICKS(step[i].ticks));
		if (!code2d_reg(step[i].index, step[i].value))
			return false;
	}
	return true;
}

static bool code2d_init(void) {
	static const struct code2d_step steps[] = {{0x00, 5, 0x0001}, {0x07, 10, 0x0000},
	        {0x02, 0, 0x0400}, {0x04, 0, 0x0000}, {0x0c, 0, 0x0001}, {0x0d, 0, 0x0616},
	        {0x0e, 0, 0x1010}, {0x03, 20, 0x000c}, {0x0e, 0, 0x2d1f}, {0x0d, 20, 0x0616},
	        {0x01, 20, 0x0215}, {0x0f, 0, 0x0000}, {0x0b, 0, 0x0000}, {0x11, 0, 0x0000},
	        {0x06, 0, 0x0000}, {0x05, 0, 0x0030}, {0x14, 0, 0xaf00}, {0x15, 0, 0x0000},
	        {0x16, 0, 0x8300}, {0x17, 0, 0xaf00}, {0x20, 0, 0x0000}, {0x30, 0, 0x0000},
	        {0x31, 0, 0x0400}, {0x32, 0, 0x0207}, {0x33, 0, 0x0700}, {0x34, 0, 0x0005},
	        {0x35, 0, 0x0703}, {0x36, 0, 0x0707}, {0x37, 0, 0x0007}, {0x3a, 0, 0x1200},
	        {0x3b, 0, 0x0009}, {0x07, 100, 0x0005}, {0x07, 20, 0x0025}, {0x07, 1, 0x0027},
	        {0x07, 15, 0x0037}};
	serial_mode(false);
	GPIO_PIN(RS) = HIGH;
	return code2d_steps(steps, sizeof(steps) / sizeof(steps[0]));
}

static void code2d_close(void) {
	lcd_select(false);
	serial_mode(false);
}

static sgold_pixels_close_fn code26_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	bool ok = code26_window(x, y, w, h);
	lcd_select(true);
	ok = ok && CODE26(CMD | 0x5c);
	GPIO_PIN(RS) = HIGH;
	return ok ? deselect : NULL;
}

static sgold_pixels_close_fn code2d_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	bool ok = code2d_reg(0x16, (uint16_t)((x + w - 1) << 8 | x)) &&
	          code2d_reg(0x17, (uint16_t)((y + h - 1) << 8 | y)) &&
	          code2d_reg(0x21, (uint16_t)(y << 8 | x));
	lcd_select(true);
	ok = ok && send_word(0x74) && send_word(0) && send_word(0x22);
	lcd_select(false);
	lcd_select(true);
	ok = ok && send_word(0x76);
	serial_mode(true);
	return ok ? code2d_close : NULL;
}

static bool code26_2d_off(void) {
	static const struct code2d_step steps[] = {{0x03, 0, 0x06cc}, {0x0d, 30, 0x0404},
	        {0x0e, 0, 0x1d1f}, {0x03, 0, 0x0000}};
	if (is(0x2d))
		return code2d_steps(steps, sizeof(steps) / sizeof(steps[0]));
	lcd_select(true);
	bool ok = CODE26(CMD | 0xae);
	lcd_select(false);
	return ok;
}

/* S1D13732 serial bridge, doc/hw/sgold-sirius.md. */
static bool pcf8882(void) {
	return is(0x32) || is(0x3c);
}

static bool bridge_register(uint16_t addr, uint16_t value) {
	return bridge_word(false, 0) && bridge_word(true, addr) && bridge_word(true, value);
}

/* The stock's register read (doc/hw/sgold-s66-card.md fact 2): the 8000 that clocks the value
 * into DIF_RB goes with RS low. */
static bool bridge_read(uint16_t addr, uint16_t *value) {
	if (!bridge_word(false, 0x4000) || !bridge_word(true, addr) || !bridge_word(true, 0))
		return false;
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = LOW;
	bool ok = send_word(0x8000);
	*value = (uint16_t)DIF_RB;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

static bool panel_byte(bool data, uint8_t value) {
	GPIO_PIN(LCD_CS) = LOW;
	if (sirius())
		return bridge_word(false, (data ? 0x1000 : 0x3000) | (value << 4));
	GPIO_PIN(RS) = data ? HIGH : LOW;
	return send_word(value);
}

static bool pcf8882_init(void) {
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(150);
	GPIO_PIN(PANEL_RESET) = LOW;
	delay_us(150);
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(14000);
	if (!panel_byte(false, 0xd2) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0xc9) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0xd6) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0x26) || !panel_byte(true, 4) || !panel_byte(false, 0x11))
		return false;
	delay_us(TICKS(27));
	if (!panel_byte(false, 0xd2) || !panel_byte(true, 1))
		return false;
	delay_us(14000);
	bool ok = panel_byte(false, 0x29) && panel_byte(false, 0x3a) && panel_byte(true, 5);
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

/* The LR38826 behind the S1D13732: register and value as single bytes. {0, n} waits n ticks. */
static bool lr_pairs(const uint8_t (*pair)[2], unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		if (!pair[i][0])
			delay_us(TICKS(pair[i][1]));
		else if (!panel_byte(false, pair[i][0]) || !panel_byte(false, pair[i][1]))
			return false;
	}
	return true;
}

static bool sirius_lr_init(void) {
	static const uint8_t pairs[][2] = {{0xfd, 0xfd}, {0xfd, 0xfd}, {0, 2}, {0xef, 0}, {0x01, 0x10},
	        {0, 4}, {0x01, 0}, {0x1b, 4}, {0xfe, 0xfe}, {0xfe, 0xfe}, {0, 1}, {0xef, 0}, {0xec, 4},
	        {0xed, 0x3f}, {0xee, 4}, {0xee, 6}, {0, 13}, {0xee, 0x0c}, {0, 2}, {0xef, 0},
	        {0x10, 0x24}, {0x15, 0x83}, {0x12, 0}, {0x16, 0xaf}, {0x13, 0}, {0x18, 0}, {0xef, 0},
	        {0x1b, 4}, {0xfe, 0xfe}, {0xfe, 0xfe}, {0, 1}, {0xef, 0xb0}, {0x60, 0}, {0xef, 0},
	        {0x7f, 1}, {0, 2}, {0xef, 0}, {0x7e, 0x0c}, {0xe1, 0xa0}, {0x7f, 1}, {0, 2},
	        {0xe1, 0xa1}, {0, 19}, {0xe2, 0x0a}, {0, 13}, {0xe2, 0x0e}, {0, 13}, {0xe2, 0x7e},
	        {0, 13}, {0xe1, 0xa3}, {0, 13}, {0x80, 1}, {0, 13}, {0xef, 0xb0}, {0x60, 0x20},
	        {0xef, 0}, {0x7f, 1}, {0, 13}, {0xef, 0xb0}, {0x60, 0x60}, {0xef, 0}, {0xe1, 0x83},
	        {0x7f, 1}, {0, 13}, {0x7e, 0x0d}, {0x7f, 1}, {0xef, 0}, {0x1b, 4}, {0xfe, 0xfe},
	        {0xfe, 0xfe}, {0, 1}};
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(TICKS(2));
	bool ok = lr_pairs(pairs, sizeof(pairs) / sizeof(pairs[0]));
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

static bool sirius_lr_window(unsigned x, unsigned y, unsigned w, unsigned h) {
	/* 14 and 17, the start address, are not in the CX75 stock's list: it only sends whole rows. */
	const uint8_t pairs[][2] = {{0xef, 0}, {0x10, 0x0c}, {0x7e, 0x8d}, {0x9d, 0}, {0x9b, 0},
	        {0x7f, 1}, {0x15, (uint8_t)(x + w - 1)}, {0x12, (uint8_t)x},
	        {0x16, (uint8_t)(y + h - 1)}, {0x13, (uint8_t)y}, {0x14, (uint8_t)x},
	        {0x17, (uint8_t)y}};
	return lr_pairs(pairs, sizeof(pairs) / sizeof(pairs[0]));
}

/* The bridge's clock runs only while its panel is found; the panel is then driven in bypass with
 * the clock off, as in the stock (doc/hw/sgold-sirius.md). */
static bool sirius_clock_on(uint16_t *mode) {
	hal_clk32_request();
	if (!bridge_register(0xc, 0x1027) || !bridge_register(0xe, 0x2840) ||
	        !bridge_register(0x10, 0x103) || !bridge_register(0x18, 0) ||
	        !bridge_register(0x12, 0))
		return false;
	delay_us(TICKS(25));
	return bridge_register(0x14, 0) && bridge_read(0x202, mode) && bridge_register(0x202, 0) &&
	       bridge_register(0x60, 0xc0);
}

/* lr: the panel takes registers with its command line high, the bridge's transfer polarity. */
static bool sirius_clock_off(uint16_t mode, bool lr) {
	uint16_t transfer;
	bool ok = bridge_read(0x3c, &transfer) &&
	          bridge_register(0x3c, (uint16_t)(transfer | (lr ? 0x80 : 0))) &&
	          bridge_register(0x60, 0) && bridge_register(0x202, mode) &&
	          bridge_register(0x14, 0x1211) && bridge_register(0x12, 0x101);
	hal_clk32_release();
	return ok;
}

static bool sirius_init(void) {
	uint16_t mode;
	GPIO_PIN(LCD_CS) = 0x300;
	if (!bridge_register(4, 0xc0) || !bridge_register(0x14, 0x1211) || !sirius_clock_on(&mode))
		return false;
	/* The panel strap answers one of the three states of the bridge's display pins. */
	static const uint8_t pins[][2] = {{0xc0, 0x31}, {0xe0, 0x30}, {0xc1, 0x32}};
	unsigned found;
	for (found = 0; found < 3; found++) {
		if (found && !bridge_register(0x60, pins[found][0]))
			return false;
		delay_us(TICKS(2));
		if (cs_level())
			break;
	}
	if (found < 3)
		set_panel(pins[found][1]);
	hal_log(HAL_LOG_INFO, "sgold: panel strap %02x: code %02X", found < 3 ? pins[found][0] : 0,
	        hal_sgold_panel()->code);
	GPIO_PIN(LCD_CS) = HIGH;
	if (!sirius_clock_off(mode, is(0x30)))
		return false;
	delay_us(140000);
	return pcf8882() ? pcf8882_init() : is(0x30) ? sirius_lr_init() : true;
}

static void sirius_close(void) {
	GPIO_PIN(BRIDGE_CS) = HIGH;
	GPIO_PIN(LCD_CS) = HIGH;
}

static sgold_pixels_close_fn sirius_open(void) {
	if (!bridge_word(false, 0xd000))
		return NULL;
	GPIO_PIN(RS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = LOW;
	return sirius_close;
}

static void byte_panel_close(void) {
	serial_mode(false);
	GPIO_PIN(LCD_CS) = HIGH;
}

/* The panels with byte commands and an SSD1286's or PCF8882's select, after their RAM write command. */
static sgold_pixels_close_fn byte_panel_open(void) {
	if (sirius())
		return sirius_open();
	GPIO_PIN(RS) = HIGH;
	serial_mode(true);
	return byte_panel_close;
}

static sgold_pixels_close_fn pcf8882_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	bool ok = panel_byte(false, 0x2a) && panel_byte(true, x) && panel_byte(true, x + w - 1) &&
	          panel_byte(false, 0x2b) && panel_byte(true, y) && panel_byte(true, y + h - 1) &&
	          panel_byte(false, 0x2c);
	return ok ? byte_panel_open() : NULL;
}

/* The small panels' DIF modes: the bridge set-up's at BR=1, the panel's at its own rate. */
static void dif_mode(bool wide, unsigned br) {
	dif_con = wide ? 0xfc030 : 0x7c030;
	dif_br = br;
	DIF_CON = 0x4000;
	DIF_CON = 0x4030;
	DIF_BR = br;
	DIF_CON = wide ? 0xf4030 : 0x74030;
	DIF_CON = wide ? 0xfc030 : 0x7c030;
}

/* The LH15KAH2 and S6B33B2 stocks select the panel again around every word: DISP_CS on GPIO26
 * and GPIO58 high, then low. */
static bool small_word(uint16_t word) {
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DISP_CS_18) = HIGH;
	GPIO_PIN(LCD_CS) = LOW;
	GPIO_PIN(DISP_CS_18) = LOW;
	return send_word(word);
}

static bool small_words(const uint16_t *words, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		if (!small_word(words[i]))
			return false;
	return true;
}

/* The small phones' straps: GPIO26 on the C65, C6V and CF75, GPIO52 on the C65, C6V and C72,
 * GPIO18 on the CF75. */
static void detect_small(void) {
	if (is(0x2a))
		return; /* the SL65 has one panel */
	bool cf75 = is(0x39), c72 = strcmp(fw89_board()->model, "C72") == 0;
	unsigned pin = cf75 ? OUTER_CS : PANEL_RESET;
	uint32_t cs = GPIO_PIN(LCD_CS), other = GPIO_PIN(pin);
	GPIO_PIN(LCD_CS) = 0x100;
	GPIO_PIN(pin) = 0x100;
	delay_us(cf75 ? TICKS(2) : TICKS(10));
	unsigned a = cs_level(), b = (GPIO_PIN(pin) & GPIO_DATA) != 0;
	GPIO_PIN(LCD_CS) = cs;
	GPIO_PIN(pin) = other;
	if (cf75)
		set_panel(a || b ? 0x39 : 0x37);
	else if (c72)
		set_panel(b ? 0x28 : 0x36);
	else
		set_panel(a && b ? 0x28 : b ? 0x29 : 0x2f);
	hal_log(HAL_LOG_INFO, "sgold: display straps GPIO26=%u GPIO%u=%u: code %02X", a, pin, b,
	        panel->code);
}

/* LH15KAH2 (C65 code 28, C72): 16-bit words at BR=3, RS high; pixels RS low. */
static const uint16_t lh15kah2_init[] = {
	0x8000, 0x0682, 0x0101, 0x0082, 0x8100, 0x0117, 0x0000, 0x0000, 0x009d, 0x0e03, 0,
	0x0400, 0x0500, 0x502e, 0x0000, 0x0015, 0x1aa0, 0x0003, 0x070b, 0x0f13, 0x171b, 0x1f23,
	0x272b, 0x2f33, 0x373b, 0x303f, 0xc000, 0x0307, 0x0b0f, 0x1317, 0x1b1f, 0x2327, 0x2b2f,
	0x3337, 0x3b50, 0x3fe0, 0x0003, 0x070b, 0x0f13, 0x171b, 0x1f23, 0x272b, 0x2f33, 0x373b,
	0x703f, 0x1851};
#define LH15KAH2_CONTRAST 10
#define LH15KAH2_GRAM_X   1

static bool lh15kah2_init_panel(void) {
	dif_mode(true, 3);
	delay_us(4600);
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(23100);
	GPIO_PIN(RS) = HIGH;
	for (unsigned i = 0; i < sizeof(lh15kah2_init) / sizeof(lh15kah2_init[0]); i++) {
		uint16_t word = lh15kah2_init[i];
		if (i == LH15KAH2_CONTRAST)
			word = (uint16_t)((uint8_t)(0xd5 - contrast) << 8);
		if (!small_word(word))
			return false;
	}
	return true;
}

static bool lh15kah2_window(unsigned x, unsigned y, unsigned w, unsigned h) {
	const uint16_t words[] = {(uint16_t)(0x0400 | (x + LH15KAH2_GRAM_X)), (uint16_t)(0x0500 | y),
	        (uint16_t)(0x0600 | (x + w - 1 + LH15KAH2_GRAM_X)), (uint16_t)(0x0700 | (y + h - 1)),
	        0x1b00};
	GPIO_PIN(RS) = HIGH;
	return small_words(words, sizeof(words) / sizeof(words[0]));
}

/* The byte-command panels: {flags | parameters, command, parameters...}, or {WAIT, ticks}. */
enum { WAIT = 0x40, CONTRAST = 0x80, COUNT = 0x3f }; /* CONTRAST: the first parameter minus it */

/* How a panel is selected and windowed. RS is low for commands, high for parameters. */
struct small_panel {
	uint8_t code, br;
	bool pulse_command, pulse_data; /* GPIO26 and GPIO58 high, then low, before it */
	bool data_low;                  /* parameters with RS low too */
	bool rows_first;
	uint8_t columns, column0, rows, row0, ram; /* window commands, GRAM offsets; ram 0: none */
};
static const struct small_panel small[] = {
        {0x29, 3, true, false, true, true, 0x43, 2, 0x42, 2, 0},
        {0x2a, 2, false, false, false, false, 0x2a, 1, 0x2b, 1, 0x2c},
        {0x2f, 3, true, false, false, false, 0x2a, 1, 0x2b, 1, 0x2c},
        {0x36, 3, true, true, false, true, 0x2a, 0, 0x2b, 0, 0x2c},
        {0x37, 2, true, true, false, false, 0x15, 4, 0x75, 0, 0x5c},
        {0x39, 2, true, true, true, false, 0x43, 0, 0x42, 2, 0},
};

static const struct small_panel *small_panel(void) {
	for (unsigned i = 0; i < sizeof(small) / sizeof(small[0]); i++)
		if (is(small[i].code))
			return &small[i];
	return NULL;
}

static void small_pulse(void) {
	lcd_select(false);
	lcd_select(true);
}

static bool small_command(const struct small_panel *p, uint8_t cmd, const uint8_t *params, unsigned n) {
	if (p->pulse_command)
		small_pulse();
	GPIO_PIN(RS) = LOW;
	bool ok = send_word(cmd);
	for (unsigned i = 0; i < n && ok; i++) {
		if (p->pulse_data)
			small_pulse();
		GPIO_PIN(RS) = p->data_low ? LOW : HIGH;
		ok = send_word(params[i]);
	}
	return ok;
}

static bool small_script(const struct small_panel *p, const uint8_t *s, size_t size) {
	for (size_t i = 0; i < size;) {
		if (s[i] == WAIT) {
			delay_us(TICKS(s[i + 1]));
			i += 2;
			continue;
		}
		unsigned n = s[i] & COUNT;
		uint8_t params[COUNT];
		memcpy(params, s + i + 2, n);
		if (s[i] & CONTRAST)
			params[0] -= contrast;
		if (!small_command(p, s[i + 1], params, n))
			return false;
		i += 2 + n;
	}
	return true;
}
#define SCRIPT(p, s) small_script(p, s, sizeof(s))

static const uint8_t l2f50250_init[] = {
        8, 0xb0, 0xca, 0x00, 0xa6, 0x98, 0x82, 0x0b, 0x00, 0x80,
        32, 0xb1, 0x00, 0x20, 0x10, 0x01, 0x00, 0x10, 0x10, 0x10, 0x10, 0x20, 0x40, 0x82, 0x08, 0x44,
        0x21, 0x12, 0x24, 0x92, 0x95, 0x2a, 0x95, 0x6a, 0xdb, 0xbf, 0xff, 0, 0, 0, 0, 0, 0, 0,
        32, 0xb2, 0x08, 0x04, 0x04, 0x01, 0x01, 0x02, 0x02, 0x02, 0x04, 0x08, 0x10, 0x21, 0x08, 0x22,
        0x11, 0x11, 0x24, 0x49, 0x25, 0x29, 0x52, 0xaa, 0xd6, 0xdf, 0xff, 0, 0, 0, 0, 0, 0, 0,
        1, 0x36, 0x00, 1, 0x3a, 0x05, 2, 0x2a, 0x01, 0x83, 2, 0x2b, 0x01, 0x83, 0, 0x11, WAIT, 1};

/* The L2F50250 steps its contrast up or down from 7F, one step a tick. */
static bool l2f50250_contrast(const struct small_panel *p) {
	int steps = contrast < 0x6a || contrast > 0x8c ? 0 : contrast - 0x7f;
	const uint8_t step = steps < 0 ? 0x9c : 0x9d;
	for (int i = steps < 0 ? -steps : steps; steps && i >= 0; i--) {
		if (!small_command(p, 0xbe, &step, 1))
			return false;
		delay_us(TICKS(1));
	}
	delay_us(TICKS(10));
	return true;
}

static const uint8_t code2f_init[] = {
        1, 0x3a, 0x05, 1, 0x26, 0x01, 2, 0x2a, 0x01, 0x82, 2, 0x2b, 0x01, 0x82, 1, 0x36, 0x10,
        1, 0x35, 0x01, CONTRAST | 1, 0x25, 0xbb, 3, 0xb6, 0x04, 0x6a, 0x22, 3, 0xb7, 0x11, 0x02, 0x15,
        2, 0xba, 0x3c, 0x02, 1, 0xbb, 0xdc, 1, 0xb1, 0x03, 4, 0xbc, 0x10, 0x05, 0x40, 0x22,
        1, 0xbe, 0x81, 1, 0xc0, 0x00, 1, 0xc1, 0x21, 1, 0xc2, 0x00,
        17, 0xb3, 0x04, 0x2a, 0x29, 0x25, 0x53, 0x66, 0x6b, 0xdb, 0xde, 0xfd, 0x5e, 0xb7, 0x2a, 0x25,
        0x91, 0x90, 0x00,
        17, 0xb4, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0x00,
        20, 0x2d, 0x00, 0x02, 0x04, 0x06, 0x08, 0x0a, 0x0c, 0x0f, 0x00, 0x02, 0x04, 0x06, 0x08, 0x0a,
        0x0c, 0x0f, 0x00, 0x05, 0x0a, 0x0f, 0, 0x11, WAIT, 10, 0, 0x29};

/* The wait stands for the stock's white frame before the second 11. */
static const uint8_t code36_init[] = {
        0, 0x01, CONTRAST | 1, 0x25, 0xc0, 0, 0x11, 0, 0x20, 0, 0x38, 0, 0x13, 1, 0x36, 0x00,
        1, 0x3a, 0x05, 48, 0x2d, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
        21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43,
        44, 45, 46, 47, 48, 2, 0x2a, 0x00, 0x7f, 4, 0xb4, 0x03, 0x08, 0x0b, 0x0e,
        4, 0xb5, 0x03, 0x08, 0x0b, 0x0e, 2, 0xba, 0x07, 0x0d, 2, 0x2b, 0x00, 0x7f, WAIT, 13,
        0, 0x11, 0, 0x29, CONTRAST | 1, 0x25, 0xc0};

static const uint8_t code37_init[] = {
        0, 0xd1, 0, 0x94, WAIT, 1, 1, 0x20, 0x0f, 1, 0x82, 0x00, 3, 0xca, 0x00, 0x27, 0x00, 0, 0xa9,
        1, 0xfb, 0x01, CONTRAST | 2, 0x81, 0x8c, 0x05, 0, 0xa7, 3, 0xbc, 0x02, 0x01, 0x00, 1, 0xbb, 0x02,
        3, 0xf1, 0xc0, 0x00, 0x00, 3, 0xf7, 0x28, 0x0e, 0x05, 4, 0x8e, 0x00, 0x00, 0x7f, 0x9f,
        2, 0xf2, 0x0c, 0x16};

static const uint8_t s6b33b2_init[] = {
        0, 0x2c, 1, 0x02, 0x01, 1, 0x20, 0x0f, 1, 0x26, 0x01, 1, 0x26, 0x09, 1, 0x26, 0x0b, 1, 0x26, 0x0f,
        1, 0x28, 0x02, 0, 0x2e, 1, 0x45, 0x00, 1, 0x53, 0x00, 1, 0x10, 0x22, 1, 0x40, 0x00, 1, 0x22, 0x22,
        1, 0x24, 0x22, CONTRAST | 1, 0x2a, 0x06, 1, 0x2b, 0x80, 1, 0x34, 0x10, 1, 0x36, 0x01,
        1, 0x53, 0x00, 1, 0x55, 0x00};

static bool code29_init(bool refresh) {
	const uint16_t words[] = {0x2c00, 0x0201, 0x1030, 0x2001, 0x2201, 0x2405, 0x260f, 0x2800,
	        (uint16_t)(0x2a00 | (uint8_t)(0x31 - contrast)), 0x3001, 0x3201, 0x3482, 0x4000};
	dif_mode(true, 3);
	GPIO_PIN(RS) = LOW;
	bool ok = small_words(words, sizeof(words) / sizeof(words[0])) && (!refresh || small_word(0x5500)) &&
	          small_word(0x5100);
	dif_mode(false, 3);
	return ok;
}

/* The stocks of codes 37 and 39 turn the display on after the first frame. */
static bool small_on;

static bool small_init(void) {
	const struct small_panel *p = small_panel();
	bool cf75 = fw89_board()->panel == FW89_PANEL_S6B33B2;
	if (is(0x28))
		return lh15kah2_init_panel();
	delay_us(cf75 ? 37000 : is(0x2a) ? 11600 : 4600);
	GPIO_PIN(PANEL_RESET) = is(0x2a) ? 0x100 : HIGH;
	delay_us(cf75 ? 11300 : is(0x2a) ? 11200 : 23100);
	dif_mode(false, p->br);
	lcd_select(true);
	small_on = false;
	switch (p->code) {
	case 0x29:
		return code29_init(false);
	case 0x2a:
		return SCRIPT(p, l2f50250_init) && l2f50250_contrast(p) && small_command(p, 0x29, NULL, 0);
	case 0x2f:
		return SCRIPT(p, code2f_init);
	case 0x36:
		return SCRIPT(p, code36_init);
	case 0x37:
		return SCRIPT(p, code37_init);
	default:
		return SCRIPT(p, s6b33b2_init);
	}
}

static bool small_window(const struct small_panel *p, unsigned x, unsigned y, unsigned w, unsigned h) {
	const uint8_t columns[] = {(uint8_t)(x + p->column0), (uint8_t)(x + w - 1 + p->column0)};
	const uint8_t rows[] = {(uint8_t)(y + p->row0), (uint8_t)(y + h - 1 + p->row0)};
	if (p->rows_first && !small_command(p, p->rows, rows, 2))
		return false;
	return small_command(p, p->columns, columns, 2) &&
	       (p->rows_first || small_command(p, p->rows, rows, 2)) &&
	       (!p->ram || small_command(p, p->ram, NULL, 0));
}

static void small_close(void) {
	lcd_select(false);
	dif_mode(false, small_panel()->br);
}

static sgold_pixels_close_fn small_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	const struct small_panel *p = small_panel();
	if (!p) {
		if (!lh15kah2_window(x, y, w, h))
			return NULL;
		lcd_select(false);
		GPIO_PIN(RS) = LOW;
		lcd_select(true);
		return deselect;
	}
	lcd_select(true);
	if (!small_window(p, x, y, w, h))
		return NULL;
	GPIO_PIN(RS) = HIGH;
	dif_mode(true, p->br);
	return small_close;
}

static bool small_waits_for_frame(void) {
	return !small_on && (is(0x37) || is(0x39));
}

/* The first frame of those: the display goes on behind it, code 37's in the pixels' mode. */
static void small_first_close(void) {
	const struct small_panel *p = small_panel();
	if (is(0x37)) {
		static const uint16_t on[] = {0xaf, 0xa7};
		GPIO_PIN(RS) = LOW;
		small_on = small_words(on, 2);
	}
	small_close();
	if (is(0x39)) {
		small_on = small_command(p, 0x51, NULL, 0);
		lcd_select(false);
	}
}

/* A phone that matched no board (hal_sgold_generic()): the S1D13732 answers its product code, the
 * bridge of the 8-bit phones doesn't (doc/hw/sgold-generic.md). Read once, in 16-bit mode, after the
 * reset. The S65 family has the same chip, wired for the LR38826 path, so a 16-bit board of the same
 * mobile type is kept; otherwise the Sirius phones are the ones with 16 MiB. */
#define S1D13732_PRODUCT 0x1c1a /* bits 15-2, without the revision */

static void probe_bridge(bool wide) {
	uint16_t code = 0;
	if (!wide)
		serial_mode(true);
	bool ok = bridge_read(0, &code);
	hal_log(HAL_LOG_INFO, "generic: bridge register 0000 = %04x%s", code, ok ? "" : " (timeout)");
	if (ok && code >> 2 == S1D13732_PRODUCT && !wide) {
		if (fw89_board()->ram_size >= 16u << 20)
			hal_sgold_generic_bridge(FW89_BRIDGE_S1D13732, true, FW89_PANEL_SSD1286);
		else
			hal_sgold_generic_bridge(FW89_BRIDGE_S1D13716, true, FW89_PANEL_LR38826);
	}
	serial_mode(fw89_board()->bridge_wide);
	set_panel(board_code());
	hal_log(HAL_LOG_INFO, "generic: display %s, %s %s (assumed panel)",
	        sirius() ? "S1D13732" : fw89_board()->bridge == FW89_BRIDGE_NONE ? "direct" : "S1D13716",
	        fw89_board()->bridge_wide ? "16-bit" : "8-bit", fw89_board()->panel_name);
}

static hal_mutex_t bridge_mutex;
static atomic_bool bridge_mutex_ready;
static bool bridge_up; /* and it carries the card */
static bool bridge_there;
static uint32_t session_disp_cs;
static bool session_narrow;

static bool bring_up(bool *card);
static bool panel_off;

bool hal_sgold_display_init(void) {
	if (!bridge_mutex_ready) {
		hal_mutex_init(&bridge_mutex);
		hal_mutex_lock(&bridge_mutex);
		bridge_mutex_ready = true;
	} else {
		hal_mutex_lock(&bridge_mutex);
	}
	bool card = false;
	init_sleeps = true;
	bool ok = bring_up(&card);
	init_sleeps = false;
	bridge_up = ok && card;
	bridge_there = ok && fw89_board()->bridge != FW89_BRIDGE_NONE;
	hal_mutex_unlock(&bridge_mutex);
	return ok;
}

static bool bring_up(bool *card) {
	bool direct = fw89_board()->bridge == FW89_BRIDGE_NONE;
	set_panel(board_code());
	if (sirius())
		GPIO_PIN(AAC_CS) = HIGH;
	bool wide = fw89_board()->bridge_wide;
	GPIO_PIN(PANEL_RESET) = LOW;
	if (!direct) {
		GPIO_PIN(PANEL_CS) = LOW;
		GPIO_PIN(BRIDGE_RESET) = LOW;
		GPIO_PIN(BRIDGE_CS) = LOW;
		GPIO_PIN(INPUT) = 2;
		/* The stock starts CLKI while the bridge is in reset (card doc fact 40). */
		if (wide && fw89_board()->has_card)
			hal_clk32_request();
	}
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
	if (!direct)
		GPIO_PIN(INPUT) = 0x204;
	DIF_CON = 0;
	if (direct) {
		/* SK65 serial DIF is wired straight to the panel. */
		serial_mode(true);
		goto detect_lr;
	}
	serial_mode(wide);
	if (wide) {
		delay_us(260);
		GPIO_PIN(BRIDGE_RESET) = HIGH;
		delay_us(16);
		GPIO_PIN(BRIDGE_RESET) = LOW;
	}
	delay_us(260);
	GPIO_PIN(BRIDGE_RESET) = HIGH;
	if (!direct && wide && fw89_board()->has_card)
		hal_clk32_release();
	GPIO_PIN(PANEL_CS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	if (hal_sgold_generic()) {
		probe_bridge(wide);
		wide = fw89_board()->bridge_wide;
	}
	if (sirius()) {
		*card = fw89_board()->has_card;
		return sirius_init();
	}
	if (wide) {
		if (!bridge_word(false, 0) || !bridge_word(true, 0x14) || !bridge_word(true, 0x1600))
			return false;
		*card = fw89_board()->has_card;
	} else if (!bridge_word(false, 0x40) || !bridge_word(true, 0x4c) ||
	           !bridge_word(true, 0) || !bridge_word(false, 0x80) || !bridge_word(true, 3)) {
		return false;
	}
	GPIO_PIN(PANEL_CS) = LOW;
	switch (fw89_board()->panel) {
	case FW89_PANEL_LH15KAH2:
	case FW89_PANEL_L2F50250:
	case FW89_PANEL_S6B33B2:
		GPIO_PIN(DISP_CS_18) = HIGH;
		detect_small();
		return small_init();
	case FW89_PANEL_SSD1286:
		detect_c75();
		return pcf8882() ? pcf8882_init() : true;
	default:
		break;
	}
	delay_us(9000);
detect_lr:
	detect_132x176();
	delay_us(24000);
	GPIO_PIN(PANEL_RESET) = HIGH;
	if (!wide && !direct)
		serial_mode(true);
	delay_us(33000);
	if (!is(0x2c))
		return is(0x26) ? code26_init() : code2d_init();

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

/* What the hardware is set to and can't be read back. */
#define STATE_WIDE   (1u << 0)
#define STATE_CARD   (1u << 1)
#define STATE_ON     (1u << 2) /* a small panel's display-on is sent */
#define STATE_CODE   4

uint32_t hal_sgold_display_state(void) {
	return (wide_mode ? STATE_WIDE : 0) | (bridge_up ? STATE_CARD : 0) |
	       (small_on ? STATE_ON : 0) | (uint32_t)hal_sgold_panel()->code << STATE_CODE;
}

void hal_sgold_display_adopt(uint32_t state) {
	wide_mode = state & STATE_WIDE;
	bridge_up = state & STATE_CARD;
	bridge_there = fw89_board()->bridge != FW89_BRIDGE_NONE;
	small_on = state & STATE_ON;
	set_panel(state >> STATE_CODE);
	hal_mutex_init(&bridge_mutex);
	bridge_mutex_ready = true;
}

static sgold_pixels_close_fn lr38826_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	if (!window(x, y, w, h))
		return NULL;
	lcd_select(false);
	GPIO_PIN(RS) = LOW;
	lcd_select(true);
	return deselect;
}

static sgold_pixels_close_fn panel_open(unsigned x, unsigned y, unsigned w, unsigned h) {
	if (is(0x28) || small_panel())
		return small_open(x, y, w, h);
	if (is(0x26))
		return code26_open(x, y, w, h);
	if (is(0x2d))
		return code2d_open(x, y, w, h);
	if (pcf8882())
		return pcf8882_open(x, y, w, h);
	if (is(0x30))
		return sirius_lr_window(x, y, w, h) ? sirius_open() : NULL;
	return lr38826_open(x, y, w, h);
}

bool hal_sgold_display_dma(void) {
	return sgold_pixels_init();
}

bool hal_sgold_display_cancel(void) {
	return sgold_pixels_cancel();
}

static bool inside(unsigned x, unsigned y, unsigned w, unsigned h) {
	unsigned width = hal_sgold_panel()->width, height = hal_sgold_panel()->height;
	return x < width && y < height && w && w <= width - x && h && h <= height - y;
}

int hal_sgold_display_write_async(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, hal_dif_done_fn done, void *arg) {
	if (panel_off || !pixels || !inside(x, y, w, h))
		return -EINVAL;
	bool first = small_waits_for_frame();
	sgold_pixels_close_fn close = panel_open(x, y, w, h);
	if (!close)
		return -ETIMEDOUT;
	if (!first)
		return sgold_pixels_send(pixels, (size_t)w * h, close, done, arg);
	int ret = sgold_pixels_send(pixels, (size_t)w * h, small_first_close, NULL, NULL);
	if (ret == 0 && done)
		done(0, arg);
	return ret;
}

bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride) {
	if (stride == w)
		return hal_sgold_display_write_async(x, y, w, h, pixels, NULL, NULL) == 0;
	if (panel_off || !pixels || !inside(x, y, w, h) || (stride && stride < w))
		return false;
	bool first = small_waits_for_frame();
	sgold_pixels_close_fn close = panel_open(x, y, w, h);
	if (!close)
		return false;
	bool ok = sgold_pixels_rows(pixels, stride, w, h);
	(first ? small_first_close : close)();
	return ok;
}

/* The stocks' display mode 1, 30 s after the light went off, and mode 0
 * (doc/hw/sgold-small-panels.md "The panel's reduced mode"). */
static bool lr38826_reduced(bool on) {
	static const uint16_t reduced[] = {0xef90, 0x4a40, 0x7f7f, 0xee04, 0x4306},
	                      full[] = {0xef90, 0x4a04, 0x7f3f, 0xee04, 0x4306},
	                      resume[] = {0xef00, 0x7e8c, 0x8200, 0x7e8d};
	const uint16_t *words = on ? reduced : full;
	bool ok = true;
	lcd_select(false);
	GPIO_PIN(RS) = HIGH;
	lcd_select(true);
	for (unsigned i = 0; i < 5 && ok; i++)
		ok = send_word(words[i]);
	hal_msleep((TICKS(on ? 2 : 5) + 999) / 1000);
	for (unsigned i = 0; i < 4 && ok && !on; i++)
		ok = send_word(resume[i]);
	lcd_select(false);
	return ok;
}

static bool code2d_reduced(bool on) {
	return code2d_reg(0x02, 0x0400) && code2d_reg(0x0b, on ? 0x0003 : 0x0000) &&
	       code2d_reg(0x07, 0x0037) && code2d_reg(0x14, 0xaf00);
}

static const uint8_t full_36[] = {CONTRAST | 1, 0x25, 0xc0, 0, 0x11, 0, 0x20, 0, 0x38, 0, 0x13, 1, 0x36,
        0x00, 1, 0x3a, 0x05, 4, 0xb4, 0x03, 0x08, 0x0b, 0x0e, 4, 0xb5, 0x03, 0x08, 0x0b, 0x0e, 2,
        0xba, 0x07, 0x0d, 0, 0x11, 0, 0x29};
static const uint8_t full_37[] = {0, 0xd1, 0, 0x94, WAIT, 1, 1, 0x20, 0x0f, 1, 0x82, 0x00, 3, 0xca,
        0x00, 0x27, 0x00, 0, 0xa9, 1, 0xfb, 0x01, CONTRAST | 2, 0x81, 0x8c, 0x05, 0, 0xa7, 3, 0xbc,
        0x02, 0x01, 0x00, 1, 0xbb, 0x02, 3, 0xf1, 0xc0, 0x00, 0x00, 3, 0xf7, 0x28, 0x0e, 0x05, 2,
        0xf2, 0x0c, 0x16, 0, 0xaf, 0, 0xa7};
static const uint8_t reduced_39[] = {1, 0x20, 0x01, WAIT, 1, 1, 0x20, 0x00, WAIT, 1, 1, 0x22, 0x03, WAIT,
        1, 1, 0x26, 0x00, WAIT, 1, 0, 0x50, WAIT, 1, 0, 0x2d};

/* Codes 37 and 39 get their whole list for mode 0; in mode 1 the stocks' refresh sends it too, with
 * the sleep command in place of the wake-up. */
static bool code37_list(bool reduced) {
	uint8_t list[sizeof(full_37)];
	memcpy(list, full_37, sizeof(list));
	if (reduced)
		list[3] = 0x95;
	return SCRIPT(small_panel(), list);
}

static bool code39_list(bool reduced) {
	return small_command(small_panel(), reduced ? 0x2d : 0x2c, NULL, 0) &&
	       small_script(small_panel(), s6b33b2_init + 2, sizeof(s6b33b2_init) - 2) &&
	       small_command(small_panel(), 0x51, NULL, 0);
}

static bool small_reduced(bool on) {
	static const uint8_t reduced_2a[] = {1, 0x26, 0x00},
	                     full_2a[] = {0, 0x13, 0, 0x38, 1, 0x26, 0x01};
	const struct small_panel *p = small_panel();
	bool ok;
	lcd_select(true);
	switch (p->code) {
	case 0x2a:
		ok = on ? SCRIPT(p, reduced_2a) : SCRIPT(p, full_2a);
		break;
	case 0x36:
		ok = on ? small_command(p, 0x39, NULL, 0) : SCRIPT(p, full_36);
		break;
	case 0x37:
		ok = on ? small_command(p, 0x95, NULL, 0) : code37_list(false);
		break;
	default:
		ok = on ? SCRIPT(p, reduced_39) : code39_list(false);
		break;
	}
	lcd_select(false);
	return ok;
}

static bool reduced_now;

bool hal_sgold_display_can_reduce(void) {
	return is(0x2c) || is(0x2d) || is(0x2a) || is(0x36) || is(0x37) || is(0x39);
}

bool hal_sgold_display_reduced(bool on) {
	if (panel_off || !hal_sgold_display_can_reduce())
		return false;
	reduced_now = on;
	if (is(0x2c))
		return lr38826_reduced(on);
	return is(0x2d) ? code2d_reduced(on) : small_reduced(on);
}

/* The registers the stocks send again every few seconds (doc/hw/sgold-small-panels.md "The periodic
 * register list"), one function for each kind of list. The window's registers are among them: every
 * frame sets them again. */
static bool lh15kah2_refresh(void) {
	static const uint16_t head[] = {0x8000, 0x0682, 0x0101, 0x0082, 0x8100, 0x0117, 0x0000, 0x0000,
	                               0x009d, 0x0e03},
	                      middle[] = {0x041a, 0x0500, 0x512e, 0x0000, 0x00a0};
	enum { CURVES = 17, CURVES_END = 45 }; /* in the start's list */
	GPIO_PIN(RS) = HIGH;
	bool ok = small_words(head, sizeof(head) / sizeof(head[0])) &&
	          small_word((uint16_t)((uint8_t)(0xd5 - contrast) << 8)) &&
	          small_words(middle, sizeof(middle) / sizeof(middle[0])) &&
	          small_words(lh15kah2_init + CURVES, CURVES_END - CURVES);
	lcd_select(false);
	return ok;
}

static bool small_refresh(void) {
	const struct small_panel *p = small_panel();
	bool ok;
	lcd_select(true);
	switch (p->code) {
	case 0x2a: {
		static const uint8_t head[] = {0, 0x10, 8, 0xb0, 0xca, 0x00, 0x0d, 0x98, 0x82, 0x0b, 0x00, 0x80},
		                     tail[] = {1, 0x3a, 0x05, 0, 0x11, WAIT, 1, 0, 0x29};
		enum { B1 = 10, B1_SIZE = 34 }; /* in the start's list */
		ok = SCRIPT(p, head) && small_script(p, l2f50250_init + B1, B1_SIZE) && SCRIPT(p, tail);
		break;
	}
	case 0x2f: {
		static const uint8_t tail[] = {0, 0x11, 0, 0x29, 0, 0x38, 0, 0x13};
		ok = small_script(p, code2f_init, sizeof(code2f_init) - 6) && SCRIPT(p, tail);
		break;
	}
	case 0x36:
		ok = reduced_now ? small_command(p, 0x39, NULL, 0) : SCRIPT(p, full_36);
		break;
	case 0x37:
		ok = code37_list(reduced_now);
		break;
	default:
		ok = code39_list(reduced_now);
		break;
	}
	lcd_select(false);
	return ok;
}

static bool code2d_refresh(void) {
	static const struct code2d_step steps[] = {{0x00, 0, 0x0001}, {0x04, 0, 0x0000}, {0x0c, 0, 0x0001},
	        {0x03, 0, 0x000c}, {0x0e, 0, 0x2d1f}, {0x0d, 0, 0x0414}, {0x01, 0, 0x0215},
	        {0x0f, 0, 0x0000}, {0x11, 0, 0x0000}, {0x06, 0, 0x0000}, {0x05, 0, 0x0030},
	        {0x15, 0, 0x0000}, {0x16, 0, 0x8300}, {0x17, 0, 0xaf00}, {0x20, 0, 0x0000},
	        {0x30, 0, 0x0000}, {0x31, 0, 0x0400}, {0x32, 0, 0x0207}, {0x33, 0, 0x0700},
	        {0x34, 0, 0x0005}, {0x35, 0, 0x0703}, {0x36, 0, 0x0707}, {0x37, 0, 0x0007},
	        {0x3a, 0, 0x1200}, {0x3b, 0, 0x0009}};
	return code2d_steps(steps, sizeof(steps) / sizeof(steps[0]));
}

/* {index, value} of the panels with byte commands and 16-bit values; the PCF8882's values are bytes. */
static bool byte_registers(const uint8_t (*reg)[3], unsigned n, unsigned bytes) {
	bool ok = true;
	for (unsigned i = 0; i < n && ok; i++) {
		ok = panel_byte(false, reg[i][0]);
		for (unsigned k = 0; k < bytes && ok; k++)
			ok = panel_byte(true, reg[i][1 + k]);
	}
	return ok;
}

static bool byte_refresh(void) {
	static const uint8_t code3d[][3] = {{0x21, 0, 0}, {0x44, 0x83, 0}, {0x45, 0xaf, 0}};
	static const uint8_t code31[][3] = {{0x00, 0, 1}, {0x10, 0x1f, 0x92}, {0x11, 0, 0x14}, {0x00, 0, 1},
	        {0x10, 0x1f, 0x92}, {0x11, 0, 0x14}, {0x28, 0, 6}, {0x02, 0, 0}, {0x12, 4, 0x0b},
	        {0x03, 0x68, 0x30}, {0x01, 0x31, 0xaf}, {0x07, 0, 0x33}, {0x44, 0x83, 0}, {0x45, 0xaf, 0},
	        {0x2c, 0x30, 0}, {0x2d, 0x31, 0x0f}};
	/* The stock starts the whole panel again before these, with a white picture. */
	static const uint8_t code32[][3] = {{0x26, 4}, {0x3a, 5}};
	bool ok = is(0x3d)   ? byte_registers(code3d, 3, 2) && panel_byte(false, 0x22)
	          : is(0x31) ? byte_registers(code31, sizeof(code31) / sizeof(code31[0]), 2)
	                     : byte_registers(code32, 2, 1);
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

int hal_sgold_display_refresh(void) {
	if (panel_off || small_waits_for_frame())
		return -EAGAIN;
	bool ok;
	if (is(0x2a) || is(0x2d)) {
		if (reduced_now)
			return -EAGAIN;
		ok = is(0x2a) ? small_refresh() : code2d_refresh();
	} else if (is(0x28)) {
		ok = lh15kah2_refresh();
	} else if (is(0x29)) {
		ok = code29_init(true);
		lcd_select(false);
	} else if (small_panel()) {
		ok = small_refresh();
	} else if (is(0x3d) || is(0x31) || is(0x32)) {
		ok = byte_refresh();
	} else {
		return -ENOTSUP;
	}
	return ok ? 0 : -EIO;
}

/* The stocks' off words of the small panels and of the C75's (doc/hw/sgold-small-panels.md
 * "Switch-off"). */
static bool small_off(void) {
	static const uint8_t sleep_in[] = {0, 0x28, WAIT, 12, 0, 0x10}, off_36[] = {0, 0x28, 0, 0x10},
	                     off_37[] = {0, 0xae, 0, 0x95, 0, 0xd3};
	static const uint16_t off_28[] = {0x1501, 0x1b03}, off_29[] = {0x2d00, 0x2600, 0x0200};
	static const uint8_t off_3d[][3] = {{0x07, 0, 0}, {0x10, 0x1f, 0x93}}, off_3c[][3] = {{0xc8, 0, 0}};
	const struct small_panel *p = small_panel();
	bool ok;

	if (is(0x3c) || is(0x3d)) {
		if (is(0x3d)) {
			ok = byte_registers(off_3d, 2, 2);
		} else {
			ok = panel_byte(false, 0x28) && byte_registers(off_3c, 1, 2);
			delay_us(TICKS(72));
			ok = ok && panel_byte(false, 0x10);
			delay_us(TICKS(3));
		}
		GPIO_PIN(LCD_CS) = HIGH;
		return ok;
	}
	lcd_select(true);
	if (is(0x28)) {
		GPIO_PIN(RS) = HIGH;
		ok = small_words(off_28, 2);
	} else if (is(0x29)) {
		dif_mode(true, 3);
		GPIO_PIN(RS) = LOW;
		ok = small_words(off_29, 3);
		dif_mode(false, 3);
	} else {
		ok = is(0x36)   ? SCRIPT(p, off_36)
		     : is(0x37) ? SCRIPT(p, off_37)
		     : is(0x39) ? SCRIPT(p, reduced_39)
		                : SCRIPT(p, sleep_in);
	}
	lcd_select(false);
	return ok;
}

bool hal_sgold_display_can_off(void) {
	return fw89_board()->bridge != FW89_BRIDGE_NONE &&
	       (is(0x2c) || is(0x26) || is(0x2d) || is(0x28) || is(0x3c) || is(0x3d) || small_panel());
}

/* The S66 and S65 stocks' LR38826 switch-off before the PMIC's POWER write
 * (doc/hw/sgold-s66-peripherals.md "Switch-off"), after a black frame: the panel's off words with
 * their waits, then the panel held in reset. */
bool hal_sgold_display_off(void) {
	if (panel_off || !hal_sgold_display_can_off())
		return false;
	static const uint16_t black[WIDTH];
	if (!(is(0x2c) || is(0x26) || is(0x2d))) {
		bool done = hal_sgold_display_write(
		                    0, 0, hal_sgold_panel()->width, hal_sgold_panel()->height, black, 0) &&
		            small_off();
		panel_off = true;
		return done;
	}
	if (!is(0x2c)) {
		bool done = hal_sgold_display_write(0, 0, WIDTH, HEIGHT, black, 0) && code26_2d_off();
		GPIO_PIN(PANEL_RESET) = LOW;
		panel_off = true;
		return done;
	}
	static const struct {
		uint16_t word;
		uint8_t wait_ms;
	} off[] = {{0xef00, 0}, {0x7e04, 58}, {0xefb0, 0}, {0x5a48, 0}, {0xef00, 0}, {0x7f01, 60},
	        {0xefb0, 0}, {0x64ff, 0}, {0x6500, 0}, {0xef00, 0}, {0x7f01, 60}, {0xe262, 92},
	        {0xe202, 60}, {0xefb0, 0}, {0xbc02, 0}, {0xef00, 0}, {0x7f01, 18}, {0xe200, 18},
	        {0x8000, 0}, {0xe204, 18}, {0xe200, 18}, {0xe100, 18}, {0xefb0, 0}, {0xbc00, 0},
	        {0xef00, 0}, {0x7f01, 60}};
	bool ok = hal_sgold_display_write(0, 0, WIDTH, HEIGHT, black, 0);
	serial_mode(true);
	GPIO_PIN(RS) = HIGH;
	for (unsigned i = 0; i < sizeof(off) / sizeof(off[0]) && ok; i++) {
		ok = command(off[i].word);
		delay_us(off[i].wait_ms * 1000u);
	}
	GPIO_PIN(PANEL_RESET) = LOW;
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DISP_CS_18) = HIGH;
	panel_off = true;
	return ok;
}

/* SSD1286 register transfers. Keep the LCD selected through command,
 * parameter bytes and the following pixel burst. */
void hal_dif_panel_reset(bool active) {
	GPIO_PIN(PANEL_RESET) = active ? LOW : HIGH;
}

static int bytes_out(const uint8_t *bytes, size_t n, bool data) {
	if (!bytes || !n)
		return -EINVAL;
	if (sirius()) {
		for (size_t i = 0; i < n; i++)
			if (!panel_byte(data, bytes[i]))
				return -ETIMEDOUT;
		return 0;
	}
	GPIO_PIN(LCD_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	for (size_t i = 0; i < n; i++) {
		if (!send_word(bytes[i])) {
			GPIO_PIN(LCD_CS) = HIGH;
			return -ETIMEDOUT;
		}
	}
	return 0;
}

int hal_dif_write_cmd(const uint8_t *bytes, size_t n) {
	return bytes_out(bytes, n, false);
}

int hal_dif_write_data(const uint8_t *bytes, size_t n) {
	return bytes_out(bytes, n, true);
}

int hal_dif_write_pixels_async(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	if (!px || !n)
		return -EINVAL;
	sgold_pixels_close_fn close = byte_panel_open();
	return close ? sgold_pixels_send(px, n, close, done, arg) : -ETIMEDOUT;
}

void hal_s66_bridge_lock(void) {
	if (bridge_mutex_ready)
		hal_mutex_lock(&bridge_mutex);
	sgold_pixels_wait();
}

void hal_s66_bridge_unlock(void) {
	if (bridge_mutex_ready)
		hal_mutex_unlock(&bridge_mutex);
}

/* The stock ends the panel's bypass (0014 bit 12) for the bridge's registers and sets it for every
 * frame (facts 8-10). FW89's display keeps it set, so a session switches it, with the S66 family's
 * GPIO55, DISP_CS_18 and the DIF's rate as the stock has them then. */
static bool session_active;

static bool bypass(bool on) {
	uint16_t config;

	return bridge_read(0x14, &config) &&
	       bridge_register(0x14, (uint16_t)(on ? config | 0x1000 : config & ~0x1000));
}

/* The S1D13716's session: its select and registers want 8-bit words, the panel's line 6 low is its
 * bypass (doc/hw/sgold-camera-s1d13716.md "Transport"). Nothing of the chip changes. */
static struct {
	bool wide;
	uint32_t con, br;
} panel_mode;

static bool narrow_start(void) {
	panel_mode.wide = wide_mode;
	panel_mode.con = dif_con;
	panel_mode.br = dif_br;
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(PANEL_CS) = HIGH;
	serial_mode(false);
	session_active = true;
	return true;
}

static void narrow_end(void) {
	GPIO_PIN(PANEL_CS) = LOW;
	dif_set(panel_mode.con, panel_mode.br);
	wide_mode = panel_mode.wide;
}

static bool session_start(void) {
	if (!fw89_board()->bridge_wide)
		return narrow_start();
	session_narrow = !wide_mode;
	if (session_narrow || is(0x26))
		serial_mode(true);
	GPIO_PIN(LCD_CS) = HIGH;
	session_disp_cs = GPIO_PIN(DISP_CS_18);
	GPIO_PIN(DISP_CS_18) = HIGH;
	if (!sirius())
		GPIO_PIN(PANEL_CS) = HIGH;
	if (fw89_board()->card_bridge->dif_br != 1)
		dif_mode(true, fw89_board()->card_bridge->dif_br);
	session_active = true;
	return bypass(false);
}

bool hal_s66_bridge_begin(void) {
	return bridge_up && hal_sgold_bridge_begin();
}

bool hal_sgold_bridge_begin(void) {
	if (!bridge_mutex_ready || !bridge_there)
		return false;
	hal_s66_bridge_lock();
	if (session_start())
		return true;
	hal_s66_bridge_end();
	return false;
}

bool hal_s66_bridge_yield(uint32_t ms) {
	hal_s66_bridge_end();
	if (ms)
		hal_msleep(ms);
	hal_s66_bridge_lock();
	return session_start();
}

void hal_s66_bridge_end(void) {
	if (!session_active) {
		hal_mutex_unlock(&bridge_mutex);
		return;
	}
	session_active = false;
	if (!fw89_board()->bridge_wide) {
		narrow_end();
		hal_mutex_unlock(&bridge_mutex);
		return;
	}
	bypass(true);
	if (!sirius())
		GPIO_PIN(PANEL_CS) = LOW;
	GPIO_PIN(DISP_CS_18) = session_disp_cs;
	if (session_narrow)
		serial_mode(false);
	else if (fw89_board()->card_bridge->dif_br != 1)
		serial_mode(true);
	else if (is(0x26))
		code26_mode();
	hal_mutex_unlock(&bridge_mutex);
}

bool hal_s66_bridge_read(uint16_t addr, uint16_t *value) {
	return bridge_read(addr, value);
}

bool hal_s66_bridge_write(uint16_t addr, uint16_t value) {
	return bridge_register(addr, value);
}

/* The stock's CPU bursts through a register that takes byte after byte (A096FE68, A096FCB0,
 * doc/hw/sgold-s66-card.md fact 4): one header, the select low until the end. */
bool hal_s66_bridge_write_bytes(uint16_t addr, const uint8_t *bytes, unsigned int n) {
	GPIO_PIN(RS) = LOW;
	GPIO_PIN(BRIDGE_CS) = LOW;
	bool ok = send_word(0);
	GPIO_PIN(RS) = HIGH;
	ok = ok && send_word(addr);
	for (unsigned int i = 0; ok && i < n; i++)
		ok = send_word(bytes[i]);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

/* The stock reads like this only a chip whose revision, 0000 bits 1-0, is 2 or more. */
bool hal_s66_bridge_read_bytes(uint16_t addr, uint8_t *bytes, unsigned int n) {
	GPIO_PIN(RS) = LOW;
	GPIO_PIN(BRIDGE_CS) = LOW;
	bool ok = send_word(0x4000);
	GPIO_PIN(RS) = HIGH;
	ok = ok && send_word(addr) && send_word(0);
	for (unsigned int i = 0; ok && i < n; i++) {
		if (i + 1 == n)
			GPIO_PIN(RS) = LOW;
		ok = send_word(i + 1 == n ? 0x8000 : 0);
		bytes[i] = (uint8_t)DIF_RB;
	}
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}
