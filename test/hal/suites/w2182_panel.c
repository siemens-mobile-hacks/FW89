/* SPDX-License-Identifier: MIT */
/*
 * The S75's panel through the W2182 (RAM boot, doc/hw/w2182.md "Hardware steps" 4): FW89's display
 * start (hal_dif_init(): the flash LED hold-off, the chip-side panel strap, the panel's reset
 * release, the pin bypass; facts 37-40), then a test pattern with the driver the strap names and
 * the backlight on for HOLD_MS. Then out of the bypass, the registers read back, and twice more
 * with the chip's CLI bypass registers (hal_w2182_cli_bypass() steps 1 and 2, fact 41) and a
 * different pattern each time: A horizontal red/green/blue bands, B vertical bands, C a
 * black-and-white checkerboard. The owner reports which patterns appeared.
 *
 * W2182 writes: the stock's own values only (facts 13, 20, 21, 37-41). PMIC writes: those of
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

static const uint16_t readback_regs[] = {0x41C, 0x420, 0x040, 0x058, 0x028, 0x018, 0x024, 0x408,
        0x40C, 0x410, 0x414, 0x418, 0x470, 0x48C, 0x490, 0x494, 0x7C0};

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

static void step(int strap, char which, const char *tag) {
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
		/* hal_dif_init() left the bypass on; step() turns it on again for A as a no-op. */
		step(strap, 'A', "pin bypass");
		tap_eq_u32("CLI bypass step 1", 0, (uint32_t)hal_w2182_cli_bypass(1));
		readback("cli1");
		step(strap, 'B', "CLI bypass step 1");
		tap_eq_u32("CLI bypass step 2", 0, (uint32_t)hal_w2182_cli_bypass(2));
		readback("cli2");
		step(strap, 'C', "CLI bypass step 2");
	}
	tap_ok(hal_w2182_flash_held_off(), "flash still held off");
	hal_w2182_power_down();
	tap_ok(!hal_w2182_flash_held_off(), "powered down");
#endif
}
