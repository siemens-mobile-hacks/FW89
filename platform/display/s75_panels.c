/* SPDX-License-Identifier: MIT */
/* W2182 pin bypass, S75v47. See doc/hw/s75-s68-panels.md for the bus sequences. */
#include <errno.h>
#include <string.h>

#include <hal/os.h>

#include "panel.h"

#define W 132
#define H 176

static int upright(const struct panel_mode *mode) {
	return mode->mirror_x || mode->mirror_y ? -ENOTSUP : 0;
}

static void reset(unsigned ms) {
	hal_dif_panel_reset(true);
	hal_msleep(ms);
	hal_dif_panel_reset(false);
}

/* Both panels power up with three bytes per pixel, on opposite CD levels. */
static int prefill(bool sharp) {
	uint8_t line[W * 3];
	memset(line, sharp ? 0 : 0xff, sizeof(line));
	for (unsigned y = 0; y < H; y++) {
		int ret = sharp ? hal_dif_write_cmd(line, sizeof(line))
		                : hal_dif_write_data(line, sizeof(line));
		if (ret < 0)
			return ret;
	}
	return 0;
}

static int philips(uint8_t cmd, int first, int last) {
	int ret = hal_dif_write_cmd(&cmd, 1);
	if (ret < 0 || first < 0)
		return ret;
	uint8_t data[] = {(uint8_t)first, (uint8_t)last};
	return hal_dif_write_data(data, last < 0 ? 1 : 2);
}

static int pcf_window(unsigned x1, unsigned y1, unsigned x2, unsigned y2) {
	int ret;
	if ((ret = philips(0x3a, 5, -1)) < 0 || (ret = philips(0x2a, x1, x2)) < 0 ||
	        (ret = philips(0x2b, y1, y2)) < 0)
		return ret;
	return philips(0x2c, -1, -1);
}

static int pcf_sleep(bool in) {
	int ret;
	if (in) {
		if ((ret = philips(0x28, -1, -1)) < 0 || (ret = philips(0xc8, 0, 0)) < 0 ||
		        (ret = philips(0x2c, -1, -1)) < 0)
			return ret;
		hal_msleep(350);
		ret = philips(0x10, -1, -1);
		hal_msleep(15);
		return ret;
	}
	if ((ret = philips(0x11, -1, -1)) < 0)
		return ret;
	hal_msleep(120);
	ret = philips(0x29, -1, -1);
	return ret < 0 ? ret : philips(0x3a, 5, -1);
}

static int pcf_init(void) {
	reset(5);
	hal_msleep(10);
	int ret = philips(0x2c, -1, -1);
	if (ret < 0 || (ret = prefill(false)) < 0 || (ret = philips(0x26, 4, -1)) < 0)
		return ret;
	return pcf_sleep(false);
}

const struct panel panel_pcf8882 = {
        .name = "pcf8882",
        .width = W,
        .height = H,
        .init = pcf_init,
        .set_mode = upright,
        .set_window = pcf_window,
        .write = panel_write_pixels,
        .sleep = pcf_sleep,
};

/* Both bytes of a Sharp register write use CD low. Wait after the pair, in ms. */
struct sharp_reg {
	uint8_t reg, value, wait;
};

static int sharp_write(const struct sharp_reg *regs, size_t n) {
	for (size_t i = 0; i < n; i++) {
		uint8_t bytes[] = {regs[i].reg, regs[i].value};
		int ret = hal_dif_write_data(bytes, sizeof(bytes));
		if (ret < 0)
			return ret;
		if (regs[i].wait)
			hal_msleep(regs[i].wait);
	}
	return 0;
}

#define SHARP(seq) sharp_write(seq, sizeof(seq) / sizeof((seq)[0]))

static int sharp_window(unsigned x1, unsigned y1, unsigned x2, unsigned y2) {
	const struct sharp_reg area[] = {
	        {0xef, 0, 0},
	        {0x10, 0x0c, 0},
	        {0x7e, 0x8d, 0},
	        {0xef, 0, 0},
	        {0x12, x1, 0},
	        {0x15, x2, 0},
	        {0x13, y1, 0},
	        {0x16, y2, 0},
	        {0x14, x1, 0},
	        {0x17, y1, 0},
	};
	return SHARP(area);
}

static int sharp_sleep(bool in) {
	static const struct sharp_reg down[] = {
	        {0xef, 0, 0},
	        {0x1b, 4, 0},
	        {0xfe, 0xfe, 0},
	        {0xfe, 0xfe, 1},
	        {0xef, 0, 0},
	        {0x7e, 0x0c, 60},
	        {0xef, 0xb0, 0},
	        {0x5a, 0x0a, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 60},
	        {0xef, 0xb0, 0},
	        {0x64, 0xff, 0},
	        {0x65, 0, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 60},
	        {0xe2, 0x6a, 90},
	        {0xef, 0xb0, 0},
	        {0x60, 0x20, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 60},
	        {0xef, 0xb0, 0},
	        {0x60, 0, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 60},
	        {0xe2, 0x0a, 30},
	        {0xe2, 0, 30},
	        {0x80, 0, 30},
	        {0xe2, 4, 20},
	        {0xe2, 0, 20},
	        {0xe1, 0, 60},
	};
	static const struct sharp_reg up[] = {
	        {0xef, 0xb0, 0},
	        {0x60, 0, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 10},
	        {0xef, 0, 0},
	        {0x7e, 0x0c, 0},
	        {0xe1, 0xa0, 0},
	        {0x7f, 1, 10},
	        {0xe1, 0xa1, 88},
	        {0xe2, 0x0a, 60},
	        {0xe2, 0x0e, 60},
	        {0xe2, 0x7e, 60},
	        {0xe1, 0xa3, 60},
	        {0x80, 1, 60},
	        {0xef, 0xb0, 0},
	        {0x60, 0x20, 0},
	        {0xef, 0, 0},
	        {0x7f, 1, 60},
	        {0xef, 0xb0, 0},
	        {0x60, 0x60, 0},
	        {0xef, 0, 0},
	        {0xe1, 0x83, 0},
	        {0x7f, 1, 60},
	        {0x7e, 0x8d, 0},
	        {0x7f, 1, 0},
	        {0xef, 0, 0},
	        {0x1b, 4, 0},
	        {0xfe, 0xfe, 0},
	        {0xfe, 0xfe, 5},
	};
	return in ? SHARP(down) : SHARP(up);
}

static int sharp_init(void) {
	static const struct sharp_reg cold[] = {
	        {0xfd, 0xfd, 0},
	        {0xfd, 0xfd, 10},
	        {0xef, 0, 0},
	        {1, 0x10, 19},
	        {1, 0, 0},
	        {0x1b, 4, 0},
	        {0xfe, 0xfe, 0},
	        {0xfe, 0xfe, 5},
	        {0xef, 0, 0},
	        {0xec, 4, 0},
	        {0xed, 0x3f, 0},
	        {0xee, 4, 0},
	        {0xee, 6, 24},
	        {0xee, 12, 10},
	        {0xef, 0, 0},
	        {0x10, 0x0c, 0},
	        {0x15, W - 1, 0},
	        {0x12, 0, 0},
	        {0x16, H - 1, 0},
	        {0x13, 0, 0},
	        {0x18, 0, 0},
	};
	static const struct sharp_reg finish[] = {
	        {0xef, 0, 0},
	        {0x1b, 4, 0},
	        {0xfe, 0xfe, 0},
	        {0xfe, 0xfe, 5},
	};
	reset(14);
	int ret = SHARP(cold);
	if (ret < 0 || (ret = prefill(true)) < 0 || (ret = SHARP(finish)) < 0)
		return ret;
	return sharp_sleep(false);
}

const struct panel panel_lr38826a = {
        .name = "lr38826a",
        .width = W,
        .height = H,
        .init = sharp_init,
        .set_mode = upright,
        .set_window = sharp_window,
        .write = panel_write_pixels,
        .sleep = sharp_sleep,
};
