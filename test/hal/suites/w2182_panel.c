/* SPDX-License-Identifier: MIT */
/*
 * The S75's panel through the W2182 (RAM boot, doc/hw/w2182.md "Hardware steps" 4): FW89's display
 * start (hal_dif_init(): the flash LED hold-off, the chip-side panel strap, the panel's reset
 * release; facts 37-40), then the stock's later register writes in stages (hal_w2182_stage(),
 * facts 44-46), each followed by a liveness check of the host bus:
 *   - the display port registers, then the pin bypass and pattern A (horizontal red/green/blue
 *     bands) with the backlight on for HOLD_MS;
 *   - the rest of the stock's first session (no clock registers), pattern B (vertical bands);
 *   - 0x7C0, pattern C (black-and-white checkerboard);
 *   - fact 20's four writes, each on a freshly powered chip after the first two stages;
 *   - all four together on a fresh chip, then, if the polled reads fail, the stock's unpolled
 *     read (the CPU may stall there: then remove the battery).
 * The owner reports which patterns appeared.
 *
 * W2182 writes: the stock's own values only (facts 13, 37-46). PMIC writes: those of
 * hal_light (the boost only while hal_w2182_flash_held_off(), D46); the backlight is off whenever
 * the chip's registers are written. In the emulator, which has no W2182, hal_dif_init() fails and
 * nothing else runs.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/dif.h>
#include <hal/light.h>
#include <hal/os.h>
#include <hal/w2182.h>

#include "../../../platform/display/panel.h"
#include "../tap.h"

#ifdef FW89_BOARD_S75
#define W         132
#define H         176
#define HOLD_MS   10000u
#define LIGHT_PWM 0x40u
#define LINES     8u

/* hal/dif's strap bits for each chip-side result (hal/src/dif/w2182.c). */
enum {
	STRAP_UNKNOWN = 1,
	STRAP_SSD1286 = 7,
	STRAP_LR38826A = 2,
	STRAP_PCF8882 = 4
};

static const uint16_t readback_regs[] = {0x41C, 0x420, 0x040, 0x058, 0x028, 0x018, 0x024, 0x19C,
        0x400, 0x404, 0x408, 0x40C, 0x410, 0x414, 0x418, 0x470, 0x48C, 0x490, 0x494, 0x7C0};

/* The GPIO block first (it answered after the CLI writes on the owner's S75), then the core's. */
static const uint16_t alive_regs[] = {0x41C, 0x420, 0x040, 0x058, 0x018, 0x028};
#define ALIVE_WAIT_MS 100u

/* The bare runtime has no C library; the SSD1286 driver's struct copy needs this. */
void *memcpy(void *dst, const void *src, size_t n) {
	uint8_t *d = dst;
	const uint8_t *s = src;

	while (n--)
		*d++ = *s++;
	return dst;
}

/* The panel driver's helpers from platform/display/display.c. */
void panel_reset(unsigned int settle_ms) {
	hal_dif_panel_reset(true);
	hal_msleep(10);
	hal_dif_panel_reset(false);
	hal_msleep(settle_ms);
}

int panel_write_pixels(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return hal_dif_write_pixels_async(px, n, done, arg);
}

static uint16_t pattern(char which, unsigned int x, unsigned int y) {
	static const uint16_t rgb[3] = {0xF800, 0x07E0, 0x001F};

	switch (which) {
		case 'A':
			return rgb[y * 3 / H];
		case 'B':
			return rgb[x * 3 / W];
		default:
			return ((x / 22 + y / 22) & 1) ? 0x0000 : 0xFFFF;
	}
}

static int draw(char which) {
	static uint16_t buf[W * LINES] __attribute__((aligned(4)));
	int ret = 0;

	for (unsigned int y0 = 0; y0 < H && ret == 0; y0 += LINES) {
		for (unsigned int y = 0; y < LINES; y++) {
			for (unsigned int x = 0; x < W; x++)
				buf[y * W + x] = pattern(which, x, y0 + y);
		}
		ret = hal_dif_write_pixels(buf, (size_t)W * LINES);
	}
	return ret;
}

static int cmd(uint8_t c, const uint8_t *data, size_t n) {
	int ret = hal_dif_write_cmd(&c, 1);
	return ret < 0 || n == 0 ? ret : hal_dif_write_data(data, n);
}

/* The stock's PCF8882 session (doc/hw/w2182.md fact 42), then a frame window. */
static int pcf8882_init(void) {
	static const uint8_t white[3] = {0xFF, 0xFF, 0xFF};
	static const uint8_t gamma = 0x04, fmt18 = 0x07, fmt16 = 0x05;
	static const uint8_t cols[2] = {0x00, W - 1}, rows[2] = {0x00, H - 1};
	int ret;

	hal_msleep(10);
	if ((ret = cmd(0x2C, NULL, 0)) < 0)
		return ret;
	for (unsigned int i = 0; i < W * H && ret == 0; i++)
		ret = hal_dif_write_data(white, sizeof(white));
	if (ret < 0 || (ret = cmd(0x26, &gamma, 1)) < 0 || (ret = cmd(0x11, NULL, 0)) < 0)
		return ret;
	hal_msleep(120);
	if ((ret = cmd(0x3A, &fmt18, 1)) < 0 || (ret = cmd(0x2A, cols, 2)) < 0 ||
	        (ret = cmd(0x2B, rows, 2)) < 0 || (ret = cmd(0x29, NULL, 0)) < 0 ||
	        (ret = cmd(0x3A, &fmt16, 1)) < 0)
		return ret;
	return 0;
}

static int pcf8882_window(void) {
	static const uint8_t fmt16 = 0x05;
	static const uint8_t cols[2] = {0x00, W - 1}, rows[2] = {0x00, H - 1};
	int ret;

	if ((ret = cmd(0x3A, &fmt16, 1)) < 0 || (ret = cmd(0x2A, cols, 2)) < 0 ||
	        (ret = cmd(0x2B, rows, 2)) < 0)
		return ret;
	return cmd(0x2C, NULL, 0);
}

static int show(int strap, char which) {
	static const struct panel_mode upright = {0};
	int ret;

	if (strap == STRAP_PCF8882) {
		if ((ret = pcf8882_init()) < 0 || (ret = pcf8882_window()) < 0)
			return ret;
	} else {
		if ((ret = panel_ssd1286.init()) < 0 || (ret = panel_ssd1286.set_mode(&upright)) < 0 ||
		        (ret = panel_ssd1286.set_window(0, 0, W - 1, H - 1)) < 0)
			return ret;
	}
	return draw(which);
}

static void readback(const char *tag) {
	for (unsigned int i = 0; i < sizeof(readback_regs) / sizeof(readback_regs[0]); i++) {
		uint32_t v = 0;
		const int ret = hal_w2182_read(readback_regs[i], &v);

		if (ret < 0)
			tap_diag("%s reg 0x%03x: read %d", tag, (unsigned)readback_regs[i], ret);
		else
			tap_diag("%s reg 0x%03x = 0x%08x", tag, (unsigned)readback_regs[i], (unsigned)v);
	}
}

static void pattern_step(int strap, char which, const char *tag) {
	tap_diag("pattern %c (%s): %s", which, tag,
	        which == 'A'   ? "horizontal bands red, green, blue from the top"
	        : which == 'B' ? "vertical bands red, green, blue from the left"
	                       : "black and white checkerboard");
	tap_eq_u32("bypass on", 0, (uint32_t)hal_w2182_bypass(true));
	tap_eq_u32("panel init and pattern", 0, (uint32_t)show(strap, which));
	tap_eq_u32("backlight on", 0, (uint32_t)hal_light_display(LIGHT_PWM));
	tap_diag("pattern %c: holding %u s", which, (unsigned)(HOLD_MS / 1000u));
	hal_msleep(HOLD_MS);
	tap_eq_u32("backlight off", 0, (uint32_t)hal_light_display(0));
	tap_eq_u32("bypass off", 0, (uint32_t)hal_w2182_bypass(false));
	readback(tag);
}

/* Reads now and ALIVE_WAIT_MS later; stops at the first failure (the bus stays stuck after one). */
static bool alive(const char *tag) {
	for (unsigned int round = 0; round < 2; round++) {
		if (round)
			hal_msleep(ALIVE_WAIT_MS);
		for (unsigned int i = 0; i < sizeof(alive_regs) / sizeof(alive_regs[0]); i++) {
			uint32_t v = 0;
			const int ret = hal_w2182_read(alive_regs[i], &v);

			if (ret < 0) {
				tap_diag("%s +%ums reg 0x%03x: read %d", tag, round * ALIVE_WAIT_MS,
				        (unsigned)alive_regs[i], ret);
				tap_ok(false, "%s: host bus alive", tag);
				return false;
			}
			tap_diag("%s +%ums reg 0x%03x = 0x%08x", tag, round * ALIVE_WAIT_MS,
			        (unsigned)alive_regs[i], (unsigned)v);
		}
	}
	tap_ok(true, "%s: host bus alive", tag);
	return true;
}

static bool stage(enum hal_w2182_stage s, const char *tag) {
	const int ret = hal_w2182_stage(s);

	tap_diag("stage %s: %d, flash held off %d", tag, ret, (int)hal_w2182_flash_held_off());
	tap_ok(ret == 0, "stage %s", tag);
	return alive(tag) && ret == 0;
}

/* Power down (backlight off), then hal_dif_init()'s chip steps again, without the bypass. */
static bool fresh_chip(void) {
	struct hal_w2182_panel p;

	hal_light_display(0);
	hal_w2182_power_down();
	const int held = hal_w2182_hold_flash_off(NULL);
	const int det = held < 0 ? held : hal_w2182_panel_detect(&p);
	tap_ok(det == 0, "fresh chip: hold-off %d, strap %d", held, det);
	return det == 0;
}

static const struct {
	enum hal_w2182_stage stage;
	const char *tag;
} clocks[] = {
        {HAL_W2182_STAGE_CLK28, "0x028"},
        {HAL_W2182_STAGE_CLK18, "0x018"},
        {HAL_W2182_STAGE_CLK24, "0x024"},
        {HAL_W2182_STAGE_IDX5, "index 5"},
};

static void clock_tests(void) {
	for (unsigned int i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		tap_diag("fact 20 alone: %s", clocks[i].tag);
		if (!fresh_chip() || !stage(HAL_W2182_STAGE_PORT, "port") ||
		        !stage(HAL_W2182_STAGE_SETUP, "setup"))
			return;
		(void)stage(clocks[i].stage, clocks[i].tag);
	}

	tap_diag("fact 20 all four, then the stock's unpolled read if the polled one fails");
	if (!fresh_chip() || !stage(HAL_W2182_STAGE_PORT, "port") ||
	        !stage(HAL_W2182_STAGE_SETUP, "setup"))
		return;
	bool ok = true;
	for (unsigned int i = 0; i < sizeof(clocks) / sizeof(clocks[0]) && ok; i++)
		ok = hal_w2182_stage(clocks[i].stage) == 0;
	if (ok && alive("fact 20"))
		return;
	for (unsigned int i = 0; i < sizeof(alive_regs) / sizeof(alive_regs[0]); i++) {
		uint32_t v = 0;

		tap_diag("unpolled read 0x%03x ...", (unsigned)alive_regs[i]);
		(void)hal_w2182_read_unpolled(alive_regs[i], &v);
		tap_diag("unpolled reg 0x%03x = 0x%08x", (unsigned)alive_regs[i], (unsigned)v);
	}
}
#endif

HALTEST_SUITE(w2182_panel) {
#ifndef FW89_BOARD_S75
	tap_skip("w2182_panel", "S75 only");
#else
	const int dif = hal_dif_init();
	if (dif < 0) {
		tap_diag("hal_dif_init %d: no W2182 held off, nothing else runs", dif);
		tap_skip("w2182_panel", "no W2182 answering (as in the emulator)");
		return;
	}
	tap_ok(hal_w2182_flash_held_off(), "flash held off");
	tap_ok(hal_w2182_bypassed(), "pin bypass on");
	const int strap = hal_dif_panel_strap();
	tap_diag("chip-side strap: %s", strap == STRAP_SSD1286    ? "ssd1286"
	                                : strap == STRAP_LR38826A ? "lr38826a (no driver: no pattern)"
	                                : strap == STRAP_PCF8882  ? "pcf8882"
	                                                          : "unknown (ssd1286 as in stock)");
	tap_eq_u32("hal_light_init", 0, (uint32_t)hal_light_init());
	if (strap == STRAP_LR38826A) {
		tap_eq_u32("bypass off", 0, (uint32_t)hal_w2182_bypass(false));
		readback("strap");
	} else {
		tap_eq_u32("bypass off", 0, (uint32_t)hal_w2182_bypass(false));
		readback("after hal_dif_init");
		if (stage(HAL_W2182_STAGE_PORT, "port")) {
			pattern_step(strap, 'A', "port registers");
			if (stage(HAL_W2182_STAGE_SETUP, "setup")) {
				pattern_step(strap, 'B', "+ first session");
				if (stage(HAL_W2182_STAGE_7C0, "0x7C0"))
					pattern_step(strap, 'C', "+ 0x7C0");
			}
		}
		clock_tests();
		hal_light_display(0);
	}
	tap_diag("flash held off at the end: %d", (int)hal_w2182_flash_held_off());

	hal_w2182_power_down();
	tap_ok(!hal_w2182_flash_held_off(), "powered down");
#endif
}
