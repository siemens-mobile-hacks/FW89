/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

#include <platform/display.h>
#include <platform/power.h>

/* As the stock, the light follows the battery's voltage where the phone's EEPROM says so. True when
 * its share changed: then the level has to be set again. */
static inline bool light_follows(int mv) {
	const struct power_light_scale *s = power_light_scale();
	return display_backlight_scale(power_light_percent(s->display, mv), power_light_percent(s->keypad, mv));
}
