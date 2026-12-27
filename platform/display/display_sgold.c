/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <board.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include <hal/stm.h>
#include "backlight_pwm.h"
#include "light_scale.h"
#include "panel.h"
#include "../power/eelite.h"
#include <platform/display.h>
#ifdef FW89_UPDATER
#include "adopt.h"
#endif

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
static struct light_scale scale;
static uint32_t started, elapsed;
static unsigned recoveries;

static int write_rect(int x1, int y1, int x2, int y2, const uint16_t *px);

/* Black over what the panel's memory held at power-on: the board brings the display up while
   the storage mounts (pmb887x_board.c), so the panel shows it until the boot image. */
static int clear(void) {
	enum { LINES = 8 };
	static const uint16_t black[132 * LINES];
	int ret = 0;
	int w = hal_sgold_panel()->width, h = hal_sgold_panel()->height;
	for (int y = 0; y < h && ret == 0; y += LINES)
		ret = write_rect(0, y, w - 1, y + LINES < h ? y + LINES - 1 : h - 1, black);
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
#ifndef FW89_UPDATER
	if (!hal_sgold_display_dma())
		hal_log(HAL_LOG_ERR, "display: no DMA, the CPU sends the pixels");
#endif
	const struct hal_sgold_panel *fitted = hal_sgold_panel();
	hal_log(HAL_LOG_INFO, "sgold: display %s %ux%u", fitted->name, fitted->width,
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

static int panel_rect(int x1, int y1, int x2, int y2, const uint16_t *px, display_done_fn done, void *arg) {
	unsigned width = x2 - x1 + 1, height = y2 - y1 + 1;
	if (ssd1286()) {
		int ret = panel_ssd1286.set_window(x1, y1, x2, y2);
		return ret < 0 ? ret : panel_ssd1286.write(px, width * height, done, arg);
	}
	return hal_sgold_display_write_async(x1, y1, width, height, px, done, arg);
}

static bool valid_rect(int x1, int y1, int x2, int y2) {
	return x1 >= 0 && y1 >= 0 && x1 <= x2 && y1 <= y2 && x2 < hal_sgold_panel()->width &&
	       y2 < hal_sgold_panel()->height;
}

static struct {
	display_done_fn done;
	void *arg;
} pending;

static void shown(void) {
	static bool logged;
	if (logged)
		return;
	logged = true;
	hal_log(HAL_LOG_INFO, "display: first frame at %lu ms", (unsigned long)(hal_time_us() / 1000u));
}

static void async_done(int status, void *arg) {
	(void)arg;
	elapsed = hal_stm_us() - started;
	pending.done(status, pending.arg);
}

/* The card's controller shares the bridge (hal/sgold.h): one whole update at a time, whose DMA may
 * still run when the lock is given back. Without done it returns after the last pixel. */
static int write_area(int x1, int y1, int x2, int y2, const uint16_t *px, display_done_fn done, void *arg) {
	if (!px || !valid_rect(x1, y1, x2, y2))
		return -EINVAL;
	hal_s66_bridge_lock();
	started = hal_stm_us();
	if (done) {
		pending.done = done;
		pending.arg = arg;
	}
	int ret = panel_rect(x1, y1, x2, y2, px, done ? async_done : NULL, NULL);
	if (!done)
		elapsed = hal_stm_us() - started;
	hal_s66_bridge_unlock();
	return ret;
}

static int write_rect(int x1, int y1, int x2, int y2, const uint16_t *px) {
	return write_area(x1, y1, x2, y2, px, NULL, NULL);
}

int display_reduced(bool on) {
	if (!initialized)
		return -ENODEV;
	if (!hal_sgold_display_can_reduce())
		return -ENOTSUP;
	hal_s66_bridge_lock();
	bool ok = hal_sgold_display_reduced(on);
	hal_s66_bridge_unlock();
	return ok ? 0 : -EIO;
}

unsigned int display_reduced_after_ms(void) {
	return fw89_board()->panel_rest_ms;
}

int display_refresh(void) {
	if (!initialized)
		return -ENODEV;
	hal_s66_bridge_lock();
	int ret = hal_sgold_display_refresh();
	hal_s66_bridge_unlock();
	return ret;
}

unsigned int display_refresh_ms(void) {
	return fw89_board()->panel_refresh_ms;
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

#ifdef FW89_UPDATER
int display_adopt(int state) {
	hal_sgold_display_adopt((uint32_t)state);
	initialized = true;
	return 0;
}
#endif

static bool light(unsigned pwm) {
	return hal_sgold_light_levels(
	        light_scaled(pwm, scale.display_cut), light_scaled(pwm, scale.keypad_cut));
}

bool display_backlight_scale(unsigned display, unsigned keypad) {
	return light_scale_set(&scale, display, keypad);
}

int display_backlight_set(unsigned level) {
	if (level > DISPLAY_BACKLIGHT_LEVELS)
		return -EINVAL;
	/* The CX70 stock's 100 %: the dark theme needs it on its panel. */
	bool full = level == DISPLAY_BACKLIGHT_LEVELS && fw89_board_is(FW89_PHONE_CX70);
	if (!light(full ? HAL_SGOLD_LIGHT_PWM_MAX : backlight_pwm[level]))
		return -EIO;
	brightness = level;
	return 0;
}

int display_backlight_dim(unsigned pwm) {
	if (!pwm || pwm > backlight_pwm[1])
		return -EINVAL;
	if (!light(pwm))
		return -EIO;
	brightness = 1;
	return 0;
}

int display_keypad_light(bool lit) {
	return hal_sgold_light_keypad(lit) ? 0 : -EIO;
}

unsigned display_backlight_get(void) {
	return brightness;
}

void display_get_info(struct display_info *info) {
	const struct hal_sgold_panel *fitted = hal_sgold_panel();
	*info = (struct display_info){.width = fitted->width,
	        .height = fitted->height,
	        .panel = fitted->name,
	        .recoveries = recoveries,
	        .panel_strap = -1};
}

uint32_t display_last_flush_us(void) {
	return elapsed;
}

int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px) {
	int ret = write_rect(x1, y1, x2, y2, px);
	if (!ret)
		shown();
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
	int ret = write_area(x1, y1, x2, y2, px, done, arg);
	if (!ret)
		shown();
	return ret;
}

bool display_recover(void) {
	if (!hal_sgold_display_cancel())
		return false;
	recoveries++;
	return true;
}

int display_flush_argb(int x1, int y1, int x2, int y2, const uint32_t *px) {
	if (!px || !valid_rect(x1, y1, x2, y2))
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

bool display_torch_available(void) {
	return false;
}

bool display_torch_on(void) {
	return false;
}

int display_torch_set(bool enable) {
	(void)enable;
	return -ENODEV;
}
