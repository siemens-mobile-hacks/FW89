/* SPDX-License-Identifier: MIT */
/*
 * Toshiba JBT6K71 (EL71, 240x320, 16-bit register indices and values over the 8-bit bus).
 * Init sequence: the bsp's validated unit/lcd/jbt6k71.c, which matches the stock EL71 firmware
 * (doc/hw/display.md, "EL71: JBT6K71").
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
	REG_MODE = 0x01D,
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
	panel_reset(110);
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

/* Not from the stock firmware: the bsp's display-on steps reversed, then standby (STB = 0). */
static int jbt_sleep(bool in) {
	int ret;

	if (in) {
		ret = write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON_STEP);
		return ret < 0 ? ret : write_reg(REG_MODE, MODE_DSTB);
	}
	ret = write_reg(REG_MODE, MODE_STB | MODE_DSTB);
	hal_msleep(1);
	if (ret == 0)
		ret = write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON_STEP);
	hal_msleep(30);
	return ret < 0 ? ret : write_reg(REG_DISPLAY_CONTROL, DISPLAY_ON);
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
};
