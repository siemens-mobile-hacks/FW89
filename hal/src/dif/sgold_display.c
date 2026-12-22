/* SPDX-License-Identifier: MIT */
/* PMB8875 serial DIF, S1D13716 passthrough, LR38826 (doc/hw/sgold-s66-peripherals.md), and the
 * 130x130 and 128x160 panels behind the same bridge (doc/hw/sgold-small-panels.md). */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/dif.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>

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

/* The stock waits for BSY after every TB write. Most 16-bit transfers
 * at BR=1 finish in a short poll. Keep the STM timeout for a stuck DIF
 * without reading the timer or saving registers on every pixel. */
static __attribute__((noinline)) bool wait_idle(void) {
	uint32_t start = hal_stm_us();
	while (DIF_CON & DIF_CON_BSY)
		if (hal_stm_us() - start >= 2000)
			return false;
	return true;
}

static inline __attribute__((always_inline)) bool send_word(uint16_t word) {
	DIF_TB = word;
	for (unsigned i = 0; i < 20; i++)
		if (!(DIF_CON & DIF_CON_BSY))
			return true;
	return wait_idle();
}

static __attribute__((noinline)) bool wait_fifo(void) {
	uint32_t start = hal_stm_us();
	while (DIF_FSTAT & DIF_FSTAT_TXFFL)
		if (hal_stm_us() - start >= 2000)
			return false;
	return true;
}

/* Pixels through the TX FIFO the stock's DMA feeds (TXFCON 0101, doc/hw/sgold-s66-peripherals.md
 * "S66 pixel DMA"): each word is queued while the one before it shifts out, so the wire doesn't
 * idle between words while the CPU polls BSY; at 26 MHz that idling doubled a frame's time. */
static inline __attribute__((always_inline)) bool fifo_empty(void) {
	for (unsigned i = 0; i < 32; i++)
		if (!(DIF_FSTAT & DIF_FSTAT_TXFFL))
			return true;
	return wait_fifo();
}

static bool send_pixels(const uint16_t *pixels, unsigned stride, unsigned w, unsigned h) {
	for (unsigned row = 0; row < h; row++, pixels += stride)
		for (unsigned col = 0; col < w; col++) {
			if (!fifo_empty())
				return false;
			DIF_TB = pixels[col];
		}
	return ((DIF_FSTAT & DIF_FSTAT_TXFFL) == 0 || wait_fifo()) && wait_idle();
}

static bool bridge_word(bool data, uint16_t word) {
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	bool ok = send_word(word);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

/* The CX70's stock moves GPIO58 with GPIO26 at every select (doc/hw/sgold-small-panels.md
 * "CX70"). */
static bool cx70(void) {
	return fw89_board_is(FW89_PHONE_CX70);
}

static void lcd_select(bool on) {
	GPIO_PIN(LCD_CS) = on ? LOW : HIGH;
	if (cx70())
		GPIO_PIN(DISP_CS_18) = on ? LOW : HIGH;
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

static void serial_mode(bool wide) {
	wide_mode = wide;
	DIF_CON = 0x4000;
	DIF_BR = 1;
	DIF_CON = wide ? 0xf4030 : 0x74030;
	DIF_CON = wide ? 0xfc030 : 0x7c030;
}

/* The CX70 stock's three 132x176 panels, told by what GPIO26 answers while RS and the data line
 * move (doc/hw/sgold-small-panels.md "CX70"): code 2C is the LR38826, codes 26 and 2D are below. */
enum { CODE_2C, CODE_26, CODE_2D };
static unsigned cx70_code;
#define TICKS(n) ((n) * 4615u)

static unsigned cs_level(void) {
	return (GPIO_PIN(LCD_CS) & GPIO_DATA) != 0;
}

static void cx70_detect(unsigned rs_low, unsigned rs_high, unsigned data_low, unsigned data_high) {
	cx70_code = rs_low || rs_high ? CODE_2C : CODE_26;
	if (!data_low && data_high)
		cx70_code = CODE_2D;
	hal_log(HAL_LOG_INFO, "sgold: panel straps rs %u%u data %u%u: code %s", rs_low, rs_high, data_low,
	        data_high, cx70_code == CODE_2C ? "2C" : cx70_code == CODE_26 ? "26" : "2D");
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

/* The gamma table (CB), the stock's 63 positions, black to white, and the user's tuning of it: the
 * owner's panel shows white darker than undriven (2026-12-22). 1-3 stretch the whole curve, 4-6
 * move the middle tones towards white, 7-9 do both. */
static const uint16_t code26_curve[] = {
	        0x11, 0x27, 0x3c, 0x4c, 0x5d, 0x6c, 0x78, 0x84, 0x90, 0x99,
	        0xa2, 0xaa, 0xb2, 0xba, 0xc0, 0xc7, 0xcc, 0xd2, 0xd7, 0xdc,
	        0xe0, 0xe4, 0xe8, 0xed, 0xf0, 0xf4, 0xf7, 0xfb, 0xfe, 0x101,
	        0x103, 0x106, 0x109, 0x10b, 0x10e, 0x110, 0x113, 0x115, 0x117, 0x119,
	        0x11c, 0x11e, 0x120, 0x122, 0x124, 0x126, 0x128, 0x12a, 0x12c, 0x12d,
	        0x12f, 0x131, 0x133, 0x135, 0x137, 0x139, 0x13b, 0x13d, 0x13f, 0x142,
	        0x144, 0x147, 0x15e,};
#define CURVE     (sizeof(code26_curve) / sizeof(code26_curve[0]))
#define CURVE_MAX 0x17fu
static unsigned code26_tune;

static uint16_t code26_level(unsigned i, unsigned tune) {
	unsigned stretch = tune >= 7 ? tune - 6 : tune <= 3 ? tune : 0;
	unsigned lift = tune >= 7 ? tune - 6 : tune >= 4 ? tune - 3 : 0;
	/* The middle tones: up to 4, 8 or 12 steps nearer white, none at the ends. */
	unsigned at = i + lift * 16u * i * (CURVE - 1 - i) / ((CURVE - 1) * (CURVE - 1));
	unsigned v = code26_curve[at < CURVE ? at : CURVE - 1];
	v += v * stretch * 3u / 100u;
	return (uint16_t)(v > CURVE_MAX ? CURVE_MAX : v);
}

static bool code26_gamma(unsigned tune) {
	bool ok = CODE26(CMD | 0xcb);
	for (unsigned i = 0; i < CURVE && ok; i++) {
		uint16_t v = code26_level(i, tune);
		ok = CODE26(v & 0xff, v >> 8);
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

static bool code26_init(void) {
	DIF_CON = 0x4000;
	DIF_BR = 1;
	DIF_CON = 0xf4050;
	DIF_CON = 0xfc050;
	lcd_select(true);
	bool ok = CODE26(CMD | 0xbc, 0x2a, CMD | 0xca, 0x4c, 0x01, 0x53, 0x00, 0x02, 0xb4, 0xb0, 0x02,
	        0x00);
	ok = ok && code26_gamma(code26_tune);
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

static bool cx70_write(unsigned x, unsigned y, unsigned w, unsigned h, const uint16_t *pixels,
        unsigned stride) {
	bool ok;
	if (cx70_code == CODE_26) {
		ok = code26_window(x, y, w, h);
		lcd_select(true);
		ok = ok && CODE26(CMD | 0x5c);
		GPIO_PIN(RS) = HIGH;
		ok = ok && send_pixels(pixels, stride, w, h);
		lcd_select(false);
		return ok;
	}
	ok = code2d_reg(0x16, (uint16_t)((x + w - 1) << 8 | x)) &&
	     code2d_reg(0x17, (uint16_t)((y + h - 1) << 8 | y)) &&
	     code2d_reg(0x21, (uint16_t)(y << 8 | x));
	lcd_select(true);
	ok = ok && send_word(0x74) && send_word(0) && send_word(0x22);
	lcd_select(false);
	lcd_select(true);
	ok = ok && send_word(0x76);
	serial_mode(true);
	ok = ok && send_pixels(pixels, stride, w, h);
	lcd_select(false);
	serial_mode(false);
	return ok;
}

static bool cx70_off(void) {
	static const struct code2d_step steps[] = {{0x03, 0, 0x06cc}, {0x0d, 30, 0x0404},
	        {0x0e, 0, 0x1d1f}, {0x03, 0, 0x0000}};
	if (cx70_code == CODE_2D)
		return code2d_steps(steps, sizeof(steps) / sizeof(steps[0]));
	lcd_select(true);
	bool ok = CODE26(CMD | 0xae);
	lcd_select(false);
	return ok;
}

/* S1D13732 serial bridge, doc/hw/sgold-sirius.md. */
static bool sirius(void) {
	return fw89_board()->bridge == FW89_BRIDGE_S1D13732;
}

static bool pcf8882(void) {
	return fw89_board()->panel == FW89_PANEL_PCF8882;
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
	return bridge_word(false, (data ? 0x1000 : 0x3000) | (value << 4));
}

static bool sirius_init(void) {
	GPIO_PIN(LCD_CS) = 0x300;
	if (!bridge_register(4, 0xc0) || !bridge_register(0x14, 0x1211) ||
	        !bridge_register(0xc, 0x1027) || !bridge_register(0xe, 0x2840) ||
	        !bridge_register(0x10, 0x103) || !bridge_register(0x18, 0) ||
	        !bridge_register(0x12, 0) || !bridge_register(0x14, 0) ||
	        !bridge_register(0x60, 0xc0))
		return false;
	if (pcf8882() && (!bridge_register(0x60, 0xe0) || !bridge_register(0x60, 0xc1)))
		return false;
	GPIO_PIN(LCD_CS) = HIGH;
	if (!bridge_register(0x60, 0))
		return false;
	delay_us(140000);
	if (!pcf8882())
		return true;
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
	delay_us(122000);
	if (!panel_byte(false, 0xd2) || !panel_byte(true, 1))
		return false;
	delay_us(14000);
	bool ok = panel_byte(false, 0x29) && panel_byte(false, 0x3a) && panel_byte(true, 5);
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

static bool sirius_pixels(const uint16_t *pixels, unsigned stride, unsigned w, unsigned h) {
	if (!bridge_word(false, 0xd000))
		return false;
	GPIO_PIN(RS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = LOW;
	bool ok = true;
	for (unsigned y = 0; y < h && ok; y++)
		for (unsigned x = 0; x < w && ok; x++)
			ok = send_word(pixels[y * stride + x]);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

/* The small panels' DIF modes: the bridge set-up's at BR=1, the panel's at its own rate. */
static void dif_mode(bool wide, unsigned br) {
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

/* The stocks' panel code from the display straps (sgold-small-panels.md): FW89 drives the one the
 * board names and logs what the straps select. */
static void small_straps(void) {
	unsigned type = fw89_board()->panel;
	uint32_t cs = GPIO_PIN(LCD_CS), reset = GPIO_PIN(PANEL_RESET);
	GPIO_PIN(LCD_CS) = 0x100;
	if (type == FW89_PANEL_LH15KAH2)
		GPIO_PIN(PANEL_RESET) = 0x100;
	delay_us(2000);
	unsigned a = (GPIO_PIN(LCD_CS) & GPIO_DATA) != 0, b = (GPIO_PIN(PANEL_RESET) & GPIO_DATA) != 0;
	GPIO_PIN(LCD_CS) = cs;
	GPIO_PIN(PANEL_RESET) = reset;
	hal_log(HAL_LOG_INFO, "sgold: display straps GPIO26=%u GPIO52=%u, driving %s", a, b,
	        fw89_board()->panel_name);
}

/* LH15KAH2 (C65 code 28, C72): 16-bit words at BR=3, RS high; pixels RS low. */
static const uint16_t lh15kah2_init[] = {
	0x8000, 0x0682, 0x0101, 0x0082, 0x8100, 0x0117, 0x0000, 0x0000, 0x009d, 0x0e03, 0x7100,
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
		/* The C72 stock's contrast word. */
		if (i == LH15KAH2_CONTRAST && strcmp(fw89_board()->model, "C72") == 0)
			word = 0x4a00;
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

/* L2F50250 (SL65): 8-bit at BR=2, commands RS low, parameters RS high, DISP_CS held low;
 * pixels 16-bit, RS high. */
static bool l2f_byte(bool data, uint8_t value) {
	GPIO_PIN(RS) = data ? HIGH : LOW;
	return send_word(value);
}

static bool l2f_command(uint8_t cmd, const uint8_t *params, unsigned n) {
	if (!l2f_byte(false, cmd))
		return false;
	for (unsigned i = 0; i < n; i++)
		if (!l2f_byte(true, params[i]))
			return false;
	return true;
}

static const uint8_t l2f_b0[] = {0xca, 0x00, 0xa6, 0x98, 0x82, 0x0b, 0x00, 0x80};
static const uint8_t l2f_b1[] = {0x00, 0x20, 0x10, 0x01, 0x00, 0x10, 0x10, 0x10, 0x10, 0x20, 0x40,
	0x82, 0x08, 0x44, 0x21, 0x12, 0x24, 0x92, 0x95, 0x2a, 0x95, 0x6a, 0xdb, 0xbf, 0xff, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t l2f_b2[] = {0x08, 0x04, 0x04, 0x01, 0x01, 0x02, 0x02, 0x02, 0x04, 0x08, 0x10,
	0x21, 0x08, 0x22, 0x11, 0x11, 0x24, 0x49, 0x25, 0x29, 0x52, 0xaa, 0xd6, 0xdf, 0xff, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
#define L2F_GRAM 1

static bool l2f50250_init_panel(void) {
	delay_us(11600);
	GPIO_PIN(PANEL_RESET) = 0x100;
	delay_us(11200);
	dif_mode(false, 2);
	GPIO_PIN(LCD_CS) = LOW;
	GPIO_PIN(DISP_CS_18) = LOW;
	static const uint8_t zero = 0, rgb565 = 5, area[] = {0x01, 0x83}, boost = 0x9d;
	if (!l2f_command(0xb0, l2f_b0, sizeof(l2f_b0)) || !l2f_command(0xb1, l2f_b1, sizeof(l2f_b1)) ||
	        !l2f_command(0xb2, l2f_b2, sizeof(l2f_b2)) || !l2f_command(0x36, &zero, 1) ||
	        !l2f_command(0x3a, &rgb565, 1) || !l2f_command(0x2a, area, 2) ||
	        !l2f_command(0x2b, area, 2) || !l2f_command(0x11, NULL, 0))
		return false;
	delay_us(2490);
	for (unsigned i = 0; i < 5; i++) {
		if (i)
			delay_us(4610);
		if (!l2f_command(0xbe, &boost, 1))
			return false;
	}
	delay_us(50770);
	return l2f_command(0x29, NULL, 0);
}

static bool l2f50250_window(unsigned x, unsigned y, unsigned w, unsigned h) {
	const uint8_t cols[] = {(uint8_t)(x + L2F_GRAM), (uint8_t)(x + w - 1 + L2F_GRAM)};
	const uint8_t rows[] = {(uint8_t)(y + L2F_GRAM), (uint8_t)(y + h - 1 + L2F_GRAM)};
	return l2f_command(0x2a, cols, 2) && l2f_command(0x2b, rows, 2) && l2f_command(0x2c, NULL, 0);
}

/* S6B33B2 (CF75 main display, code 39): every byte RS low with DISP_CS pulsed, 8-bit at BR=2;
 * pixels 16-bit, RS high. Rows start at GRAM row 2. */
static const uint8_t s6b33b2_init[] = {
	0x2c, 0x02, 0x01, 0x20, 0x0f, 0x26, 0x01, 0x26, 0x09, 0x26, 0x0b, 0x26, 0x0f, 0x28, 0x02,
	0x2e, 0x45, 0x00, 0x53, 0x00, 0x10, 0x22, 0x40, 0x00, 0x22, 0x22, 0x24, 0x22, 0x2a, 0x79,
	0x2b, 0x80, 0x34, 0x10, 0x36, 0x01, 0x53, 0x00, 0x55, 0x00};
#define S6B33B2_GRAM_Y 2
static bool s6b33b2_on;

static bool s6b33b2_init_panel(void) {
	delay_us(37000);
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(11300);
	dif_mode(false, 2);
	GPIO_PIN(RS) = LOW;
	s6b33b2_on = false;
	for (unsigned i = 0; i < sizeof(s6b33b2_init); i++)
		if (!small_word(s6b33b2_init[i]))
			return false;
	return true;
}

static bool s6b33b2_window(unsigned x, unsigned y, unsigned w, unsigned h) {
	const uint16_t words[] = {0x43, (uint16_t)x, (uint16_t)(x + w - 1), 0x42,
	        (uint16_t)(y + S6B33B2_GRAM_Y), (uint16_t)(y + h - 1 + S6B33B2_GRAM_Y)};
	GPIO_PIN(RS) = LOW;
	return small_words(words, sizeof(words) / sizeof(words[0]));
}

static bool small_panel(void) {
	unsigned panel = fw89_board()->panel;
	return panel == FW89_PANEL_LH15KAH2 || panel == FW89_PANEL_L2F50250 ||
	       panel == FW89_PANEL_S6B33B2;
}

static bool small_init(void) {
	GPIO_PIN(DISP_CS_18) = HIGH;
	small_straps();
	switch (fw89_board()->panel) {
	case FW89_PANEL_LH15KAH2:
		return lh15kah2_init_panel();
	case FW89_PANEL_L2F50250:
		return l2f50250_init_panel();
	default:
		return s6b33b2_init_panel();
	}
}

static bool small_write(unsigned x, unsigned y, unsigned w, unsigned h, const uint16_t *pixels,
        unsigned stride) {
	unsigned panel = fw89_board()->panel;
	bool ok = panel == FW89_PANEL_LH15KAH2 ? lh15kah2_window(x, y, w, h)
	          : panel == FW89_PANEL_L2F50250 ? l2f50250_window(x, y, w, h)
	                                         : s6b33b2_window(x, y, w, h);
	if (!ok)
		return false;
	if (panel != FW89_PANEL_LH15KAH2)
		dif_mode(true, 2);
	GPIO_PIN(RS) = panel == FW89_PANEL_LH15KAH2 ? LOW : HIGH;
	for (unsigned row = 0; row < h && ok; row++)
		for (unsigned col = 0; col < w && ok; col++)
			ok = send_word(pixels[row * stride + col]);
	if (panel != FW89_PANEL_LH15KAH2)
		dif_mode(false, 2);
	/* The S6B33B2 stock turns the display on after its first frame. */
	if (ok && panel == FW89_PANEL_S6B33B2 && !s6b33b2_on) {
		GPIO_PIN(RS) = LOW;
		ok = small_word(0x51);
		s6b33b2_on = ok;
	}
	return ok;
}

/* A phone that matched no board (hal_sgold_generic()): the S1D13732 answers its product code,
 * the S1D13716 doesn't (doc/hw/sgold-generic.md). Read once, in 16-bit mode, after the reset. */
#define S1D13732_PRODUCT 0x706b

static void probe_bridge(bool wide) {
	uint16_t code = 0;
	if (!wide)
		serial_mode(true);
	bool ok = bridge_read(0, &code);
	if (!wide)
		serial_mode(false);
	hal_log(HAL_LOG_INFO, "generic: bridge register 0000 = %04x%s", code, ok ? "" : " (timeout)");
	if (ok && code == S1D13732_PRODUCT && !sirius())
		hal_sgold_generic_bridge(FW89_BRIDGE_S1D13732, true, FW89_PANEL_SSD1286);
	hal_log(HAL_LOG_INFO, "generic: display %s, %s %s (assumed panel)",
	        sirius() ? "S1D13732" : fw89_board()->bridge == FW89_BRIDGE_NONE ? "direct" : "S1D13716",
	        fw89_board()->bridge_wide ? "16-bit" : "8-bit", fw89_board()->panel_name);
}

void hal_s66_bridge_clk32(uint32_t *con2, uint32_t *pin) {
	GPIO_PIN(GPIO_DSPIN0) = HAL_GPIO_OUT_ALT(1);
	hal_irqstate_t state = hal_irq_save();
	CGU_CON2 |= CGU_CON2_CLK32K_EN;
	hal_irq_restore(state);
	if (con2)
		*con2 = CGU_CON2;
	if (pin)
		*pin = GPIO_PIN(GPIO_DSPIN0);
}

static hal_mutex_t bridge_mutex;
static atomic_bool bridge_mutex_ready;
static bool bridge_up;
static uint32_t session_disp_cs;
static bool session_narrow;

static bool bring_up(bool *card);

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
	hal_mutex_unlock(&bridge_mutex);
	return ok;
}

static bool bring_up(bool *card) {
	bool direct = fw89_board()->bridge == FW89_BRIDGE_NONE;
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
			hal_s66_bridge_clk32(NULL, NULL);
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
		delay_us(24000);
		goto release_lr;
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
	GPIO_PIN(PANEL_CS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	if (hal_sgold_generic())
		probe_bridge(wide);
	if (sirius())
		return sirius_init();
	if (wide) {
		if (!bridge_word(false, 0) || !bridge_word(true, 0x14) || !bridge_word(true, 0x1600))
			return false;
		*card = fw89_board()->has_card;
	} else if (!bridge_word(false, 0x40) || !bridge_word(true, 0x4c) ||
	           !bridge_word(true, 0) || !bridge_word(false, 0x80) || !bridge_word(true, 3)) {
		return false;
	}
	GPIO_PIN(PANEL_CS) = LOW;
	if (small_panel())
		return small_init();
	delay_us(9000);
	GPIO_PIN(LCD_CS) = 0x300;
	if (fw89_board()->panel == FW89_PANEL_SSD1286) {
		delay_us(44000);
		GPIO_PIN(LCD_CS) = HIGH;
		return true;
	}
	GPIO_PIN(RS) = LOW;
	delay_us(19000);
	unsigned rs_low = cs_level();
	GPIO_PIN(RS) = HIGH;
	delay_us(19000);
	unsigned rs_high = cs_level();
	GPIO_PIN(DATA) = LOW;
	delay_us(19000);
	unsigned data_low = cs_level();
	GPIO_PIN(DATA) = HIGH;
	delay_us(19000);
	unsigned data_high = cs_level();
	lcd_select(false);
	GPIO_PIN(DATA) = SERIAL;
	if (cx70())
		cx70_detect(rs_low, rs_high, data_low, data_high);
	delay_us(24000);
release_lr:
	GPIO_PIN(PANEL_RESET) = HIGH;
	if (!wide && !direct)
		serial_mode(true);
	delay_us(33000);
	if (cx70_code != CODE_2C)
		return cx70_code == CODE_26 ? code26_init() : code2d_init();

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

static bool panel_off;

bool hal_sgold_display_tunable(void) {
	return cx70() && cx70_code == CODE_26;
}

bool hal_sgold_display_tune(unsigned tune) {
	if (tune > HAL_SGOLD_DISPLAY_TUNE_MAX)
		return false;
	code26_tune = tune;
	if (!hal_sgold_display_tunable() || panel_off)
		return true;
	lcd_select(true);
	bool ok = code26_gamma(tune);
	lcd_select(false);
	return ok;
}

bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride) {
	unsigned width = fw89_board()->panel_width, height = fw89_board()->panel_height;
	if (panel_off || !pixels || x >= width || y >= height || !w || w > width - x || !h ||
	        h > height - y || stride < w)
		return false;
	if (small_panel())
		return small_write(x, y, w, h, pixels, stride);
	if (cx70_code != CODE_2C)
		return cx70_write(x, y, w, h, pixels, stride);
	if (pcf8882())
		return panel_byte(false, 0x2a) && panel_byte(true, x) && panel_byte(true, x + w - 1) &&
		       panel_byte(false, 0x2b) && panel_byte(true, y) && panel_byte(true, y + h - 1) &&
		       panel_byte(false, 0x2c) && sirius_pixels(pixels, stride, w, h);
	if (!window(x, y, w, h))
		return false;
	GPIO_PIN(RS) = LOW;
	bool ok = send_pixels(pixels, stride, w, h);
	lcd_select(false);
	return ok;
}

/* The S66 and S65 stocks' LR38826 switch-off before the PMIC's POWER write
 * (doc/hw/sgold-s66-peripherals.md "Switch-off"), after a black frame: the panel's off words with
 * their waits, then the panel held in reset. */
bool hal_sgold_display_off(void) {
	if (panel_off || fw89_board()->panel != FW89_PANEL_LR38826 ||
	        fw89_board()->bridge == FW89_BRIDGE_NONE)
		return false;
	static const uint16_t black[WIDTH];
	if (cx70_code != CODE_2C) {
		bool done = cx70_write(0, 0, WIDTH, HEIGHT, black, 0) && cx70_off();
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
	bool ok = window(0, 0, WIDTH, HEIGHT);
	GPIO_PIN(RS) = LOW;
	ok = ok && send_pixels(black, 0, WIDTH, HEIGHT);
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
	if (sirius()) {
		if (!sirius_pixels(px, n, n, 1))
			return -ETIMEDOUT;
		if (done)
			done(0, arg);
		return 0;
	}
	GPIO_PIN(RS) = HIGH;
	serial_mode(true);
	int status = 0;
	for (size_t i = 0; i < n; i++) {
		if (!send_word(px[i])) {
			status = -ETIMEDOUT;
			break;
		}
	}
	GPIO_PIN(LCD_CS) = HIGH;
	serial_mode(false);
	if (status == 0 && done)
		done(status, arg);
	return status;
}

void hal_s66_bridge_lock(void) {
	if (bridge_mutex_ready)
		hal_mutex_lock(&bridge_mutex);
}

void hal_s66_bridge_unlock(void) {
	if (bridge_mutex_ready)
		hal_mutex_unlock(&bridge_mutex);
}

/* Between frames the stock has 0014 bit 12 clear and DISP_CS_18 high (facts 9-10); FW89's
 * display keeps 0014 at 1600 and doesn't drive DISP_CS_18, so a session switches both. */
static bool session_active;

static bool session_start(void) {
	if (!bridge_up)
		return false;
	session_narrow = !wide_mode;
	if (session_narrow)
		serial_mode(true);
	GPIO_PIN(LCD_CS) = HIGH;
	session_disp_cs = GPIO_PIN(DISP_CS_18);
	GPIO_PIN(DISP_CS_18) = HIGH;
	session_active = true;
	return bridge_register(0x14, 0x0600);
}

bool hal_s66_bridge_begin(void) {
	if (!bridge_mutex_ready)
		return false;
	hal_mutex_lock(&bridge_mutex);
	if (session_start())
		return true;
	hal_s66_bridge_end();
	return false;
}

bool hal_s66_bridge_yield(uint32_t ms) {
	hal_s66_bridge_end();
	if (ms)
		hal_msleep(ms);
	hal_mutex_lock(&bridge_mutex);
	return session_start();
}

void hal_s66_bridge_end(void) {
	if (!session_active) {
		hal_mutex_unlock(&bridge_mutex);
		return;
	}
	session_active = false;
	bridge_register(0x14, 0x1600);
	GPIO_PIN(DISP_CS_18) = session_disp_cs;
	if (session_narrow)
		serial_mode(false);
	hal_mutex_unlock(&bridge_mutex);
}

bool hal_s66_bridge_read(uint16_t addr, uint16_t *value) {
	return bridge_read(addr, value);
}

bool hal_s66_bridge_write(uint16_t addr, uint16_t value) {
	return bridge_register(addr, value);
}
