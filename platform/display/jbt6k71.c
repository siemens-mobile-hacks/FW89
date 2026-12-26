/* SPDX-License-Identifier: MIT */
/*
 * Toshiba JBT6K71 (EL71, 240x320, 16-bit register indices and values over the 8-bit bus).
 * Init sequence: the bsp's validated unit/lcd/jbt6k71.c, which matches the stock EL71 firmware
 * (doc/hw/display.md, "EL71: JBT6K71"). Sleep, wake-up and off: the stock EL71's sequences
 * (display.md facts 70-72).
 *
 * Mounting: the EL71 has the panel rotated by 180 degrees. With the stock DISPLAY_CONTROL
 * (UD = 0) the gate scan already turns the picture over vertically, so the upright screen is the
 * GRAM mirrored in x only: screen (x, y) is GRAM (239 - x, y). The driver applies that mirror
 * through the window registers and the x counter direction (ENTRY_MODE ID0 = 0), like the stock
 * firmware.
 */
#include <errno.h>

#include <board.h>
#include <hal/dif.h>
#include <hal/os.h>

#include "panel.h"

#define W 240
#define H 320

enum {
	REG_OSCILLATION = 0x000,
	REG_ENTRY_MODE = 0x003,
	REG_DISPLAY_MODE_1 = 0x007,
	REG_GATE_SCAN = 0x01C,
	REG_MODE = 0x01D,
	REG_OFF_TIMING = 0x01E, /* written 000A before the off ramp; meaning not known */
	REG_DISPLAY_CONTROL = 0x100,
	REG_AUTO_MANAGEMENT = 0x101,
	REG_RAM_ADDRESS_LOW = 0x200,
	REG_RAM_ADDRESS_HIGH = 0x201,
	REG_GRAM_DATA = 0x202,
	REG_HSA = 0x406,
	REG_HEA = 0x407,
	REG_VSA = 0x408,
	REG_VEA = 0x409,
	REG_UNLOCK = 0x5FF,
	REG_DEEP_STANDBY = 0x6FF, /* written 0000 before the oscillator stops; meaning not known */
};

#define ENTRY_MODE_HWM    0x0100u
#define ENTRY_MODE_ID0    0x0010u /* x counter runs up */
#define ENTRY_MODE_ID1    0x0020u /* y counter runs up */
#define MODE_STB          0x0001u
#define MODE_DSTB         0x0004u
#define DISPLAY_ON_STEP   0xC010u
#define DISPLAY_ON        0xF7FEu
#define DEVICE_CODE       0x7114u
#define MOUNTED_UPSIDE_DN (fw89_board()->panel_rotation == 180)

static const struct {
	uint16_t reg, value;
} init_regs[] = {
        {0x000, 0x0001},
        {0x001, 0x0027},
        {0x002, 0x0200},
        {0x003, 0x0120},
        {0x007, 0x4004},
        {0x00D, 0x0011},
        {0x012, 0x0303},
        {0x013, 0x0102},
        {0x01C, 0x0000},
        {0x102, 0x00F6},
        {0x103, 0x0007},
        {0x105, 0x0111},
        {0x300, 0x0200},
        {0x301, 0x0002},
        {0x302, 0x0000},
        {0x303, 0x0300},
        {0x304, 0x0700},
        {0x305, 0x0070},
        {0x402, 0x0000},
        {0x403, 0x013F},
        {0x406, 0x0000},
        {0x407, 0x00EF},
        {0x408, 0x0000},
        {0x409, 0x013F},
        {0x200, 0x00EF},
        {0x201, 0x0000},
};
#define INIT_REGS_BEFORE_WINDOW 18 /* up to 0305 */

static const struct {
	uint16_t reg, value;
} restore[] = {
        {0x102, 0x00F6},
        {0x00D, 0x0011},
        {0x002, 0x0200},
        {REG_ENTRY_MODE, 0}, /* the current address mode */
        {REG_DISPLAY_MODE_1, 0x4004},
        {REG_GATE_SCAN, 0x0000},
        {0x402, 0x0000},
        {0x403, 0x013F},
        {REG_HSA, 0x0000},
        {REG_HEA, 0x00EF},
        {REG_VSA, 0x0000},
        {REG_VEA, 0x013F},
        {REG_RAM_ADDRESS_LOW, 0x00EF},
        {REG_RAM_ADDRESS_HIGH, 0x0000},
};

static const struct {
	uint16_t value, ms;
} off_steps[] = {
        {0xF7EE, 50},
        {0xF012, 50},
        {0xE011, 50},
        {0xC011, 50},
        {0x4010, 25},
        {0x0010, 0},
};

static struct panel_mode gram_mode;

static int write_index(uint16_t reg) {
	const uint8_t b[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};

	return hal_dif_write_cmd(b, sizeof(b));
}

static int write_reg(uint16_t reg, uint16_t value) {
	const uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)value};
	int ret = write_index(reg);

	return ret < 0 ? ret : hal_dif_write_data(b, sizeof(b));
}

static int apply_entry_mode(void) {
	uint16_t v = ENTRY_MODE_HWM | (gram_mode.mirror_x ? 0 : ENTRY_MODE_ID0) |
	             (gram_mode.mirror_y ? 0 : ENTRY_MODE_ID1);

	return write_reg(REG_ENTRY_MODE, v);
}

static int jbt_set_mode(const struct panel_mode *mode) {
	gram_mode.mirror_x = mode->mirror_x != MOUNTED_UPSIDE_DN;
	gram_mode.mirror_y = mode->mirror_y;
	return apply_entry_mode();
}

static int jbt_probe(uint32_t *id) {
	uint8_t code[8];
	int ret = write_index(REG_OSCILLATION);

	if (ret == 0)
		ret = hal_dif_read_data(code, sizeof(code));
	if (ret < 0)
		return ret;
	*id = (uint32_t)code[0] << 8 | code[1];
	for (unsigned int i = 2; i < sizeof(code); i += 2) {
		if (code[i] != code[0] || code[i + 1] != code[1])
			*id = 0;
	}
	return 0;
}

static int jbt_init(void) {
	int ret = 0;

	gram_mode = (struct panel_mode){.mirror_x = MOUNTED_UPSIDE_DN};
	panel_reset(120);
	for (int i = 0; i < 3 && ret == 0; i++) {
		ret = write_index(REG_OSCILLATION);
		hal_msleep(1);
	}
	if (ret == 0)
		ret = write_reg(REG_UNLOCK, 0x0000);
	if (ret == 0)
		ret = hal_dif_sync();
	if (ret == 0)
		ret = write_reg(REG_MODE, MODE_STB | MODE_DSTB);
	hal_msleep(1);
	for (size_t i = 0; i < sizeof(init_regs) / sizeof(init_regs[0]) && ret == 0; i++)
		ret = write_reg(init_regs[i].reg, init_regs[i].value);
	if (ret == 0)
		ret = write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON_STEP);
	hal_msleep(30);
	if (ret == 0)
		ret = write_reg(REG_AUTO_MANAGEMENT, 0x0001);
	if (ret == 0)
		ret = write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON);
	return ret == 0 ? apply_entry_mode() : ret;
}

static int jbt_set_window(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	unsigned int hs, he, x, vs, ve, y;
	int ret;

	panel_axis(x1, x2, W, gram_mode.mirror_x, &hs, &he, &x);
	panel_axis(y1, y2, H, gram_mode.mirror_y, &vs, &ve, &y);
	if ((ret = write_reg(REG_HSA, (uint16_t)hs)) < 0 ||
	        (ret = write_reg(REG_HEA, (uint16_t)he)) < 0 ||
	        (ret = write_reg(REG_VSA, (uint16_t)vs)) < 0 ||
	        (ret = write_reg(REG_VEA, (uint16_t)ve)) < 0 ||
	        (ret = write_reg(REG_RAM_ADDRESS_LOW, (uint16_t)x)) < 0 ||
	        (ret = write_reg(REG_RAM_ADDRESS_HIGH, (uint16_t)y)) < 0)
		return ret;
	return write_index(REG_GRAM_DATA);
}

/* The stock's restore_regs (doc/hw/display.md fact 70): power and mode registers, full window. */
static int restore_regs(void) {
	int ret = 0;

	for (size_t i = 0; i < sizeof(restore) / sizeof(restore[0]) && ret == 0; i++) {
		if (restore[i].reg == REG_ENTRY_MODE)
			ret = apply_entry_mode();
		else
			ret = write_reg(restore[i].reg, restore[i].value);
		if (restore[i].reg == REG_GATE_SCAN)
			hal_msleep(1);
	}
	return ret;
}

/* The stock's display-off ramp (fact 71): restore_regs, then DISPLAY_CONTROL down in steps. */
static int display_off_ramp(void) {
	int ret = restore_regs();

	if (ret == 0)
		ret = write_reg(REG_OFF_TIMING, 0x000A);
	for (size_t i = 0; i < sizeof(off_steps) / sizeof(off_steps[0]) && ret == 0; i++) {
		ret = write_reg(REG_DISPLAY_CONTROL, off_steps[i].value);
		if (off_steps[i].ms)
			hal_msleep(off_steps[i].ms);
	}
	return ret;
}

/* The stock's re-init after a wake-up (fact 72): no reset and no 0x0000 commands. */
static int reinit(void) {
	int ret = write_reg(REG_UNLOCK, 0x0000);

	if (ret == 0)
		ret = hal_dif_sync();
	if (ret == 0)
		ret = write_reg(REG_MODE, MODE_STB | MODE_DSTB);
	hal_msleep(1);
	for (size_t i = 0; i < INIT_REGS_BEFORE_WINDOW && ret == 0; i++)
		ret = init_regs[i].reg == REG_ENTRY_MODE ? apply_entry_mode()
		                                         : write_reg(init_regs[i].reg, init_regs[i].value);
	return ret < 0 ? ret : write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON);
}

/* The stock's power mode 3 and back (fact 72). Unlike in deep standby the oscillator runs on. */
static int jbt_idle(bool in) {
	static const uint16_t regs[][2] = {
	        {0x102, 0x00F6}, {0x002, 0x0200}, {REG_DISPLAY_MODE_1, 0x0004}, {0x00D, 0x0110},
	        {REG_GATE_SCAN, 0x0000}};
	int ret = restore_regs();

	if (!in) {
		hal_msleep(10);
		return ret < 0 ? ret : reinit();
	}
	for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]) && ret == 0; i++)
		ret = write_reg(regs[i][0], regs[i][1]);
	hal_msleep(1);
	return ret;
}

/* In: the off ramp, then deep standby. Out: restore_regs, 10 ms, the re-init (facts 71, 72). */
static int jbt_sleep(bool in) {
	int ret;

	if (!in)
		return jbt_idle(false);
	ret = display_off_ramp();
	if (ret == 0)
		ret = write_reg(REG_DEEP_STANDBY, 0x0000);
	return ret < 0 ? ret : write_reg(REG_OSCILLATION, 0x0000);
}

/* Switching off: the off ramp, 5 ms, the panel's reset held (fact 71). */
static int jbt_off(void) {
	int ret = display_off_ramp();

	hal_msleep(5);
	hal_dif_panel_reset(true);
	return ret;
}

const struct panel panel_jbt6k71 = {
        .name = "jbt6k71",
        .width = W,
        .height = H,
        .id = DEVICE_CODE,
        .probe = jbt_probe,
        .init = jbt_init,
        .set_mode = jbt_set_mode,
        .set_window = jbt_set_window,
        .write = panel_write_pixels,
        .sleep = jbt_sleep,
        .idle = jbt_idle,
        .off = jbt_off,
};
