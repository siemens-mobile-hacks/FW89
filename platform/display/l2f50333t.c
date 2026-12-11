/* SPDX-License-Identifier: MIT */
/*
 * Epson L2F50333T (S68, 132x176, 8-bit commands with byte parameters). The set-up is the stock
 * S68 firmware's, byte for byte (doc/hw/board-s68.md facts 7-10). Its MADCTL (0x09) turns the
 * picture by 180 degrees for the panel's mounting and selects BGR, so screen (x, y) is the
 * window's (x, y) and windows need no mapping. Only the upright mode is offered, the one FW89
 * uses; mirrored modes would need the controller's MADCTL semantics checked on a phone.
 */
#include <errno.h>

#include <hal/dif.h>
#include <hal/os.h>

#include "panel.h"

#define W 132
#define H 176

enum {
	CMD_SLPIN = 0x10,
	CMD_SLPOUT = 0x11,
	CMD_GAMSET = 0x26,
	CMD_DISPOFF = 0x28,
	CMD_DISPON = 0x29,
	CMD_CASET = 0x2A,
	CMD_PASET = 0x2B,
	CMD_RAMWR = 0x2C,
	CMD_RGBSET = 0x2D,
	CMD_MADCTL = 0x36,
	CMD_COLMOD = 0x3A,
	CMD_DISCTL = 0xB0,
	CMD_GCP64 = 0xB1,
	CMD_GCP16 = 0xB2,
	CMD_GCP_BA = 0xBA,
	CMD_GCP_BF = 0xBF,
	CMD_VOLCNT = 0xBE,
	CMD_IFMOD = 0xC2,
};

#define MADCTL_STOCK   0x09u /* fact 8 */
#define COLMOD_RGB565  0x05u
#define VOLCNT_STOCK   0x9Du /* fact 9 */
#define VOLCNT_STEPS   3
#define VOLCNT_FIRST_MS 44u
#define VOLCNT_STEP_MS 23u
#define RESET_SETTLE_MS 2u
#define GCP_BYTES      60
#define RGBSET_BYTES   128

static const uint8_t disctl[] = {0x01, 0x94, 0x00, 0xB2, 0x00, 0xB0, 0x01, 0x10,
                                 0x04, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00};

static const uint8_t gcp64[GCP_BYTES] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x40, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x10, 0x04, 0x02, 0x01, 0x02,
        0x08, 0x20, 0x82, 0x11, 0x11, 0x12, 0x44, 0x94, 0x95, 0x4A, 0xAA, 0xAA, 0xB5, 0xB5, 0xAD,
        0x55, 0x02, 0x04, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t gcp16[GCP_BYTES] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x40, 0x00, 0x01, 0x00, 0x01, 0x00, 0x08, 0x00,
        0x80, 0x40, 0x40, 0x81, 0x04, 0x22, 0x11, 0x22, 0x24, 0xA4, 0xA9, 0x55, 0x5A, 0xB6, 0xBB,
        0x76, 0xDB, 0x52, 0x10, 0x20, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t zeros[GCP_BYTES];

static int cmd(uint8_t c, const uint8_t *params, size_t n) {
	int ret = hal_dif_write_cmd(&c, 1);

	return ret < 0 || n == 0 ? ret : hal_dif_write_data(params, n);
}

static int cmd1(uint8_t c, uint8_t param) {
	return cmd(c, &param, 1);
}

/* 32 red levels 0, 2 ... 60, 63; 64 green levels 0-63; blue as red (fact 8). */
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

static int window(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	const uint8_t cols[] = {(uint8_t)(x1 >> 8), (uint8_t)x1, (uint8_t)(x2 >> 8), (uint8_t)x2};
	const uint8_t rows[] = {(uint8_t)(y1 >> 8), (uint8_t)y1, (uint8_t)(y2 >> 8), (uint8_t)y2};
	int ret = cmd(CMD_CASET, cols, sizeof(cols));

	return ret < 0 ? ret : cmd(CMD_PASET, rows, sizeof(rows));
}

static int l2f_init(void) {
	int ret;

	panel_reset(RESET_SETTLE_MS);
	if ((ret = cmd(CMD_DISCTL, disctl, sizeof(disctl))) < 0 ||
	        (ret = cmd(CMD_GCP64, gcp64, sizeof(gcp64))) < 0 ||
	        (ret = cmd(CMD_GCP16, gcp16, sizeof(gcp16))) < 0 ||
	        (ret = cmd(CMD_GCP_BA, zeros, sizeof(zeros))) < 0 ||
	        (ret = cmd(CMD_GCP_BF, zeros, sizeof(zeros))) < 0 || (ret = send_rgbset()) < 0 ||
	        (ret = cmd1(CMD_MADCTL, MADCTL_STOCK)) < 0 || (ret = cmd1(CMD_GAMSET, 0x01)) < 0 ||
	        (ret = cmd1(CMD_IFMOD, 0x00)) < 0 || (ret = cmd1(CMD_COLMOD, COLMOD_RGB565)) < 0 ||
	        (ret = window(0, 0, W - 1, H - 1)) < 0 || (ret = cmd(CMD_SLPOUT, NULL, 0)) < 0)
		return ret;
	hal_msleep(VOLCNT_FIRST_MS);
	for (int i = 0; i < VOLCNT_STEPS; i++) {
		if (i)
			hal_msleep(VOLCNT_STEP_MS);
		if ((ret = cmd1(CMD_VOLCNT, VOLCNT_STOCK)) < 0)
			return ret;
	}
	/* The stock sends DISPON once its first frames are out (fact 10); FW89 at the end of the
	 * set-up, before display.c clears the GRAM. */
	return cmd(CMD_DISPON, NULL, 0);
}

static int l2f_set_mode(const struct panel_mode *mode) {
	return mode->mirror_x || mode->mirror_y ? -ENOTSUP : 0;
}

static int l2f_set_window(unsigned int x1, unsigned int y1, unsigned int x2, unsigned int y2) {
	int ret = cmd1(CMD_COLMOD, COLMOD_RGB565);

	if (ret == 0)
		ret = window(x1, y1, x2, y2);
	return ret < 0 ? ret : cmd(CMD_RAMWR, NULL, 0);
}

/* Not from the stock firmware: DCS display off and sleep in, and back. */
static int l2f_sleep(bool in) {
	int ret;

	if (in) {
		ret = cmd(CMD_DISPOFF, NULL, 0);
		return ret < 0 ? ret : cmd(CMD_SLPIN, NULL, 0);
	}
	ret = cmd(CMD_SLPOUT, NULL, 0);
	hal_msleep(VOLCNT_FIRST_MS);
	return ret < 0 ? ret : cmd(CMD_DISPON, NULL, 0);
}

const struct panel panel_l2f50333t = {
        .name = "l2f50333t",
        .width = W,
        .height = H,
        .init = l2f_init,
        .set_mode = l2f_set_mode,
        .set_window = l2f_set_window,
        .write = panel_write_pixels,
        .sleep = l2f_sleep,
};
