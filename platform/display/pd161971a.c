/* SPDX-License-Identifier: MIT */
/*
 * Epson PD161971A (the EL71/E71 driver table's type 3, 240x320): MIPI-DCS style 8-bit commands
 * with byte parameters on the same DIF CS1 bus as the JBT6K71. Reset, set-up, windows, sleep and
 * off are the stock firmware's (doc/hw/display.md, "EL71/E71: PD161971A", facts 77-84). The
 * stock writes MADCTL 0 for an upright picture, so screen (x, y) is GRAM (x, y); mirrors use
 * the DCS MX and MY bits.
 */
#include <errno.h>

#include <hal/dif.h>
#include <hal/os.h>

#include "panel.h"

#define W 240
#define H 320

enum {
	CMD_SLPIN = 0x10,
	CMD_SLPOUT = 0x11,
	CMD_NORON = 0x13,
	CMD_INVOFF = 0x20,
	CMD_DISPOFF = 0x28,
	CMD_DISPON = 0x29,
	CMD_CASET = 0x2A,
	CMD_PASET = 0x2B,
	CMD_RAMWR = 0x2C,
	CMD_RGBSET = 0x2D,
	CMD_MADCTL = 0x36,
	CMD_IDMOFF = 0x38,
	CMD_COLMOD = 0x3A,
};

#define MADCTL_MY 0x80u
#define MADCTL_MX 0x40u
#define COLMOD_RGB565 0x05u

/* Fact 78: the stock's LCDTIM1 and LCDTIM2 for this panel. */
#define TIM1 0x00010400u
#define TIM2 0x03010400u

/* Stock waits in 4.615 ms ticks: 10 per reset phase, 2 after SLPOUT and COLMOD, 150 at off. */
#define RESET_PHASE_MS 47u
#define SLPOUT_MS      10u
#define OFF_MS         693u
#define RGBSET_BYTES   128

static uint8_t madctl;

static int cmd(uint8_t c, const uint8_t *params, size_t n) {
	int ret = hal_dif_write_cmd(&c, 1);

	return ret < 0 || n == 0 ? ret : hal_dif_write_data(params, n);
}

static int cmd1(uint8_t c, uint8_t param) {
	return cmd(c, &param, 1);
}

/* 32 red levels 0, 2 ... 60, 63; 64 green levels 0-63; blue as red (fact 79). */
static int send_rgbset(void) {
	uint8_t t[RGBSET_BYTES];

	for (unsigned int i = 0; i < 32; i++) {
		t[i] = (uint8_t)(i == 31 ? 0x3F : i * 2);
		t[96 + i] = t[i];
	}
	for (unsigned int i = 0; i < 64; i++)
		t[32 + i] = (uint8_t)i;
	return cmd(CMD_RGBSET, t, sizeof(t));
}

/* Fact 77: two reset pulses. */
static void reset(void) {
	for (int i = 0; i < 2; i++) {
		hal_dif_panel_reset(true);
		hal_msleep(RESET_PHASE_MS);
		hal_dif_panel_reset(false);
		hal_msleep(RESET_PHASE_MS);
	}
}

static int pd_init(void) {
	int ret;

	if ((ret = hal_dif_set_write_timing(TIM1, TIM2)) < 0)
		return ret;
	reset();
	madctl = 0;
	if ((ret = cmd(CMD_SLPOUT, NULL, 0)) < 0)
		return ret;
	hal_msleep(SLPOUT_MS);
	if ((ret = send_rgbset()) < 0 || (ret = cmd1(CMD_COLMOD, COLMOD_RGB565)) < 0)
		return ret;
	hal_msleep(SLPOUT_MS);
	/* The stock sends DISPON from its separate "on" step (fact 80); FW89 at the end of the
	 * set-up, before display.c clears the GRAM. */
	if ((ret = cmd1(CMD_MADCTL, madctl)) < 0)
		return ret;
	return cmd(CMD_DISPON, NULL, 0);
}

static int pd_set_mode(const struct panel_mode *mode) {
	madctl = (uint8_t)((mode->mirror_x ? MADCTL_MX : 0u) | (mode->mirror_y ? MADCTL_MY : 0u));
	return cmd1(CMD_MADCTL, madctl);
}

static int pd_set_window(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	const uint8_t cols[] = {(uint8_t)(x1 >> 8), (uint8_t)x1, (uint8_t)(x2 >> 8), (uint8_t)x2};
	const uint8_t rows[] = {(uint8_t)(y1 >> 8), (uint8_t)y1, (uint8_t)(y2 >> 8), (uint8_t)y2};
	int ret;

	if ((ret = cmd(CMD_CASET, cols, sizeof(cols))) < 0 ||
	        (ret = cmd(CMD_PASET, rows, sizeof(rows))) < 0)
		return ret;
	return cmd(CMD_RAMWR, NULL, 0);
}

/* Fact 82: deep standby is SLPIN; the wake-up SLPOUT, IDMOFF, NORON, INVOFF, then DISPON. */
static int pd_sleep(bool in) {
	int ret;

	if (in)
		return cmd(CMD_SLPIN, NULL, 0);
	if ((ret = cmd(CMD_SLPOUT, NULL, 0)) < 0)
		return ret;
	hal_msleep(SLPOUT_MS);
	if ((ret = cmd(CMD_IDMOFF, NULL, 0)) < 0 || (ret = cmd(CMD_NORON, NULL, 0)) < 0 ||
	        (ret = cmd(CMD_INVOFF, NULL, 0)) < 0)
		return ret;
	return cmd(CMD_DISPON, NULL, 0);
}

/* Fact 81. */
static int pd_off(void) {
	int ret = cmd(CMD_DISPOFF, NULL, 0);

	if (ret < 0)
		return ret;
	hal_msleep(OFF_MS);
	ret = cmd(CMD_SLPIN, NULL, 0);
	hal_dif_panel_reset(true);
	return ret;
}

const struct panel panel_pd161971a = {
        .name = "pd161971a",
        .width = W,
        .height = H,
        .init = pd_init,
        .set_mode = pd_set_mode,
        .set_window = pd_set_window,
        .write = panel_write_pixels,
        .sleep = pd_sleep,
        .off = pd_off,
};
