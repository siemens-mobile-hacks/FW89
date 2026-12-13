/* SPDX-License-Identifier: MIT */
/* The diagnostic only exposes blocking RGB565 updates and one tested brightness. */
#include <errno.h>
#include <hal/sgold.h>
#include <platform/display.h>

int display_init(void) {
	return hal_sgold_display_init() ? 0 : -EIO;
}

int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px) {
	if (!px || x1 < 0 || y1 < 0 || x1 > x2 || y1 > y2 || x2 >= 132 || y2 >= 176)
		return -EINVAL;
	unsigned width = x2 - x1 + 1;
	return hal_sgold_display_write(x1, y1, width, y2 - y1 + 1, px, width) ? 0 : -EIO;
}

int display_backlight_set(unsigned level) {
	if (level > 1)
		return -EINVAL;
	return hal_sgold_light(level != 0) ? 0 : -EIO;
}
