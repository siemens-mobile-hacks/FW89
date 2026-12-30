/* SPDX-License-Identifier: MIT */
/*
 * Solomon SSD1286 (S75, 132x176, 8-bit register indices, 16-bit values). Init sequence: the
 * stock S75 firmware, which the bsp's unit/lcd/ssd1286.c also follows (doc/hw/display.md,
 * "S75: SSD1286"). The stock register values show the picture upright: screen (x, y) is GRAM
 * (x, y).
 */
#include <errno.h>

#include <hal/dif.h>
#include <hal/os.h>

#include "panel.h"

#define W 132
#define H 176

enum {
	REG_OSCILLATION = 0x00,
	REG_DRIVER_OUTPUT = 0x01,
	REG_DRIVE_AC = 0x02,
	REG_ENTRY_MODE = 0x03,
	REG_DISPLAY_CONTROL = 0x07,
	REG_POWER_1 = 0x10,
	REG_POWER_2 = 0x11,
	REG_POWER_3 = 0x12,
	REG_POWER_4 = 0x13,
	REG_RAM_ADDRESS = 0x21,
	REG_RAM_DATA = 0x22,
	REG_VCOM_OTP_1 = 0x28,
	REG_VCOM_OTP_2 = 0x29,
	REG_TEST_2C = 0x2C,
	REG_TEST_2D = 0x2D,
	REG_FIRST_DISPLAY_DRIVE = 0x42,
	REG_H_WINDOW = 0x44,
	REG_V_WINDOW = 0x45,
};

#define ENTRY_MODE_BASE 0x6800u /* DFM = 3 (65k colours, two transfers per pixel), OEDEF */
#define ENTRY_MODE_ID0  0x0010u /* x counter runs up */
#define ENTRY_MODE_ID1  0x0020u /* y counter runs up */
#define POWER_1         0x1F92u
#define POWER_1_SLP     0x0001u
#define DISPLAY_ON      0x0033u
#define DEVICE_CODE     0x1286u

static const struct {
	uint8_t reg;
	uint16_t value;
} init_regs[] = {
        {REG_OSCILLATION, 0x0001},
        {REG_POWER_1, POWER_1},
        {REG_POWER_2, 0x0014},
        {REG_OSCILLATION, 0x0001},
        {REG_POWER_1, POWER_1},
        {REG_POWER_2, 0x0014},
        {REG_VCOM_OTP_1, 0x0006},
        {REG_DRIVE_AC, 0x0000},
        {REG_POWER_3, 0x040B},
        {REG_ENTRY_MODE, 0x6830},
        {REG_DRIVER_OUTPUT, 0x31AF},
};

static const struct {
	uint8_t reg;
	uint16_t value;
} on_regs[] = {
        {REG_DISPLAY_CONTROL, DISPLAY_ON},
        {REG_H_WINDOW, 0x8300},
        {REG_V_WINDOW, 0xAF00},
        {REG_TEST_2C, 0x3000},
        {REG_TEST_2D, 0x310F},
};

static struct panel_mode gram_mode;

static int write_index(uint8_t reg) {
	return hal_dif_write_cmd(&reg, 1);
}

static int write_reg(uint8_t reg, uint16_t value) {
	const uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)value};
	int ret = write_index(reg);

	return ret < 0 ? ret : hal_dif_write_data(b, sizeof(b));
}

static uint16_t entry_mode(void) {
	return ENTRY_MODE_BASE | (gram_mode.mirror_x ? 0 : ENTRY_MODE_ID0) |
	       (gram_mode.mirror_y ? 0 : ENTRY_MODE_ID1);
}

static int ssd_set_mode(const struct panel_mode *mode) {
	gram_mode = *mode;
	return write_reg(REG_ENTRY_MODE, entry_mode());
}

static int ssd_init(void) {
	int ret = 0;

	panel_reset(10);
	for (size_t i = 0; i < sizeof(init_regs) / sizeof(init_regs[0]) && ret == 0; i++)
		ret = write_reg(init_regs[i].reg, init_regs[i].value);
	/* The stock firmware spends 41 ms here filling the GRAM byte by byte. */
	hal_msleep(40);
	for (size_t i = 0; i < sizeof(on_regs) / sizeof(on_regs[0]) && ret == 0; i++)
		ret = write_reg(on_regs[i].reg, on_regs[i].value);
	return ret == 0 ? write_reg(REG_ENTRY_MODE, entry_mode()) : ret;
}

static int ssd_set_window(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	unsigned int hs, he, x, vs, ve, y;
	int ret;

	panel_axis(x1, x2, W, gram_mode.mirror_x, &hs, &he, &x);
	panel_axis(y1, y2, H, gram_mode.mirror_y, &vs, &ve, &y);
	if ((ret = write_reg(REG_H_WINDOW, (uint16_t)(he << 8 | hs))) < 0 ||
	        (ret = write_reg(REG_V_WINDOW, (uint16_t)(ve << 8 | vs))) < 0 ||
	        (ret = write_reg(REG_RAM_ADDRESS, (uint16_t)(y << 8 | x))) < 0)
		return ret;
	return write_index(REG_RAM_DATA);
}

/* S75v47 sleep-in and direct-DIF normal mode (doc/hw/s75-s68-panels.md). */
static int ssd_sleep(bool in) {
	if (in) {
		int ret = write_reg(REG_DISPLAY_CONTROL, 0x0000);
		return ret < 0 ? ret : write_reg(REG_POWER_1, POWER_1 | POWER_1_SLP);
	}
	const struct {
		uint8_t reg;
		uint16_t value;
	} wake[] = {
	        {REG_OSCILLATION, 0x0001},
	        {REG_POWER_1, POWER_1},
	        {REG_POWER_2, 0x0014},
	        {REG_VCOM_OTP_1, 0x0006},
	        {REG_OSCILLATION, 0x0001},
	        {REG_POWER_1, POWER_1},
	        {REG_POWER_2, 0x0014},
	        {REG_DRIVE_AC, 0x0000},
	        {REG_POWER_3, 0x040B},
	        {REG_ENTRY_MODE, entry_mode()},
	        {REG_DRIVER_OUTPUT, 0x31AF},
	        {REG_DISPLAY_CONTROL, DISPLAY_ON},
	        {REG_FIRST_DISPLAY_DRIVE, 0xAF00},
	        {REG_RAM_ADDRESS, 0x0000},
	        {REG_H_WINDOW, 0x8300},
	        {REG_V_WINDOW, 0xAF00},
	        {REG_TEST_2C, 0x3000},
	        {REG_VCOM_OTP_2, 0x0000},
	        {REG_POWER_4, 0x3000},
	        {REG_TEST_2D, 0x310F},
	};
	for (size_t i = 0; i < sizeof(wake) / sizeof(wake[0]); i++) {
		int ret = write_reg(wake[i].reg, wake[i].value);
		if (ret < 0)
			return ret;
	}
	return 0;
}

const struct panel panel_ssd1286 = {
        .name = "ssd1286",
        .width = W,
        .height = H,
        .id = DEVICE_CODE,
        .init = ssd_init,
        .set_mode = ssd_set_mode,
        .set_window = ssd_set_window,
        .sleep = ssd_sleep,
};
