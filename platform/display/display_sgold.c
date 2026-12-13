/* SPDX-License-Identifier: MIT */
/* The diagnostic only exposes blocking RGB565 updates and one tested brightness. */
#include <errno.h>
#include <board.h>
#include <hal/sgold.h>
#include <hal/os.h>
#include "panel.h"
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

int display_init(void) {
	if (!hal_sgold_display_init())
		return -EIO;
	hal_log(HAL_LOG_INFO, "sgold: display %s 132x176", fw89_board()->panel_name);
	if (fw89_board()->panel == FW89_PANEL_SSD1286)
		return panel_ssd1286.init();
	return 0;
}

int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px) {
	if (!px || x1 < 0 || y1 < 0 || x1 > x2 || y1 > y2 || x2 >= 132 || y2 >= 176)
		return -EINVAL;
	unsigned width = x2 - x1 + 1;
	if (fw89_board()->panel == FW89_PANEL_SSD1286) {
		int ret = panel_ssd1286.set_window(x1, y1, x2, y2);
		if (ret < 0)
			return ret;
		return panel_ssd1286.write(px, width * (y2 - y1 + 1), NULL, NULL);
	}
	return hal_sgold_display_write(x1, y1, width, y2 - y1 + 1, px, width) ? 0 : -EIO;
}

int display_backlight_set(unsigned level) {
	if (level > 1)
		return -EINVAL;
	return hal_sgold_light(level != 0) ? 0 : -EIO;
}
