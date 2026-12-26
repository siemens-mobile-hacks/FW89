/* SPDX-License-Identifier: MIT */
/* Panel writes are synchronous. */
#include <errno.h>
#include <string.h>
#include <board.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include <hal/stm.h>
#include "backlight_pwm.h"
#include "panel.h"
#include "../power/eelite.h"
#include <platform/display.h>

void panel_reset(unsigned settle_ms) {
	hal_dif_panel_reset(true);
	hal_msleep(24);
	hal_dif_panel_reset(false);
	hal_msleep(settle_ms + 2);
}

int panel_write_pixels(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return hal_dif_write_pixels_async(px, n, done, arg);
}

static bool initialized;
static unsigned brightness;
static uint32_t elapsed;

static int write_rect(int x1, int y1, int x2, int y2, const uint16_t *px);

/* Black over what the panel's memory held at power-on: the board brings the display up while
   the storage mounts (pmb887x_board.c), so the panel shows it until the boot image. */
static int clear(void) {
	enum { LINES = 8 };
	static const uint16_t black[132 * LINES];
	int ret = 0;
	for (int y = 0; y < 176 && ret == 0; y += LINES)
		ret = write_rect(0, y, 131, y + LINES - 1 < 175 ? y + LINES - 1 : 175, black);
	return ret;
}

static bool ssd1286(void) {
	uint8_t code = hal_sgold_panel()->code;
	return code == 0x31 || code == 0x3d;
}

/* The stock's contrast setting for the small panels (doc/hw/sgold-small-panels.md "Contrast"). */
static void load_contrast(void) {
	enum { CONTRAST_BLOCK = 5007, EEFULL_SIZE = 0x40000 };
	uint32_t at = fw89_board()->eefull, len = 0;
	uint8_t block[8], version;
	if (at && eefull_read((const uint8_t *)(uintptr_t)at, EEFULL_SIZE, CONTRAST_BLOCK, block,
	                  sizeof(block), &len, &version) == 0 && len && version == 0)
		hal_sgold_display_contrast(block[0]);
}

int display_init(void) {
	if (initialized)
		return 0;
	load_contrast();
	if (!hal_sgold_display_init())
		return -EIO;
	const struct hal_sgold_panel *fitted = hal_sgold_panel();
	hal_log(HAL_LOG_INFO, "sgold: display %s 132x176 on %ux%u", fitted->name, fitted->width,
	        fitted->height);
	if (ssd1286()) {
		hal_s66_bridge_lock();
		int ret = panel_ssd1286.init();
		hal_s66_bridge_unlock();
		if (ret < 0)
			return ret;
	}
	int ret = clear();
	if (ret < 0)
		return ret;
	initialized = true;
	return 0;
}

static int panel_rect(int x1, int y1, int x2, int y2, const uint16_t *px, unsigned stride) {
	unsigned width = x2 - x1 + 1;
	if (ssd1286()) {
		int ret = panel_ssd1286.set_window(x1, y1, x2, y2);
		if (ret < 0)
			return ret;
		if (stride == width)
			return panel_ssd1286.write(px, width * (y2 - y1 + 1), NULL, NULL);
		for (int y = y1; y <= y2 && ret >= 0; y++, px += stride)
			ret = panel_ssd1286.write(px, width, NULL, NULL);
		return ret;
	}
	return hal_sgold_display_write(x1, y1, width, y2 - y1 + 1, px, stride) ? 0 : -EIO;
}

/* The UI is 132x176 on every SGOLD; a smaller panel shows its top left and the rest is dropped,
 * with no layout of its own yet. The S66 card controller shares the bridge (hal/sgold.h): one
 * whole update at a time. */
static int write_rect(int x1, int y1, int x2, int y2, const uint16_t *px) {
	if (!px || x1 < 0 || y1 < 0 || x1 > x2 || y1 > y2 || x2 >= 132 || y2 >= 176)
		return -EINVAL;
	int width = hal_sgold_panel()->width, height = hal_sgold_panel()->height;
	if (x1 >= width || y1 >= height)
		return 0;
	unsigned stride = x2 - x1 + 1;
	hal_s66_bridge_lock();
	int ret = panel_rect(x1, y1, x2 < width ? x2 : width - 1, y2 < height ? y2 : height - 1, px,
	        stride);
	hal_s66_bridge_unlock();
	return ret;
}

int display_off(void) {
	if (!initialized)
		return -ENODEV;
	uint8_t code = hal_sgold_panel()->code;
	if (code != 0x2c && code != 0x26 && code != 0x2d)
		return -ENOTSUP;
	hal_s66_bridge_lock();
	bool ok = hal_sgold_display_off();
	hal_s66_bridge_unlock();
	return ok ? 0 : -EIO;
}

int display_backlight_set(unsigned level) {
	if (level > DISPLAY_BACKLIGHT_LEVELS)
		return -EINVAL;
	/* The CX70 stock's 100 %: the dark theme needs it on its panel. */
	bool full = level == DISPLAY_BACKLIGHT_LEVELS && fw89_board_is(FW89_PHONE_CX70);
	if (!hal_sgold_light_pwm(full ? HAL_SGOLD_LIGHT_PWM_MAX : backlight_pwm[level]))
		return -EIO;
	brightness = level;
	return 0;
}

int display_backlight_dim(unsigned pwm) {
	if (!pwm || pwm > backlight_pwm[1])
		return -EINVAL;
	if (!hal_sgold_light_pwm(pwm))
		return -EIO;
	brightness = 1;
	return 0;
}

unsigned display_backlight_get(void) {
	return brightness;
}

void display_get_info(struct display_info *info) {
	*info = (struct display_info){.width = 132, .height = 176, .panel = hal_sgold_panel()->name,
	        .panel_strap = -1};
}

uint32_t display_last_flush_us(void) {
	return elapsed;
}

int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px) {
	static bool shown;
	uint32_t start = hal_stm_us();
	int ret = write_rect(x1, y1, x2, y2, px);
	elapsed = hal_stm_us() - start;
	if (!shown && !ret) {
		shown = true;
		hal_log(HAL_LOG_INFO, "display: first frame at %lu ms",
		        (unsigned long)(hal_time_us() / 1000u));
	}
	return ret;
}

int display_flush_copy(int x1, int y1, int x2, int y2, const uint16_t *px, uint16_t *copy) {
	int ret = display_flush(x1, y1, x2, y2, px);
	if (!ret && copy)
		memcpy(copy, px, (size_t)(x2 - x1 + 1) * (y2 - y1 + 1) * sizeof(*copy));
	return ret;
}

int display_flush_async(
        int x1, int y1, int x2, int y2, const uint16_t *px, display_done_fn done, void *arg) {
	int ret = display_flush(x1, y1, x2, y2, px);
	if (!ret && done)
		done(0, arg);
	return ret;
}

bool display_recover(void) {
	/* Synchronous writes leave no transfer pending after display_flush_async returns. */
	return false;
}

int display_flush_argb(int x1, int y1, int x2, int y2, const uint32_t *px) {
	if (!px || x1 < 0 || y1 < 0 || x1 > x2 || y1 > y2 || x2 >= 132 || y2 >= 176)
		return -EINVAL;
	uint32_t start = hal_stm_us();
	uint16_t row[132];
	for (int y = y1; y <= y2; ++y) {
		for (int x = x1; x <= x2; ++x) {
			uint32_t c = *px++;
			row[x - x1] = (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31));
		}
		int ret = write_rect(x1, y, x2, y, row);
		if (ret < 0)
			return ret;
	}
	elapsed = hal_stm_us() - start;
	return 0;
}

/* No colour matrix on the SGOLD path. The video renderer can supply RGB565. */
int display_flush_vuy(int x1, int y1, int x2, int y2, const uint32_t *px) {
	(void)x1;
	(void)y1;
	(void)x2;
	(void)y2;
	(void)px;
	return -ENOTSUP;
}
