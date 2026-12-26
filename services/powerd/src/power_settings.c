/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <platform/display.h>
#include <powerd/powerd.h>

#include "power_settings.h"

static const struct settings_key keys[] = {
        SETTINGS_KEY_INT(POWERD_SET_BRIGHTNESS, "brightness", DISPLAY_BACKLIGHT_DEFAULT, 1,
                DISPLAY_BACKLIGHT_LEVELS),
        SETTINGS_KEY_INT(POWERD_SET_BACKLIGHT_S, "backlight_s", 30, 5, 600),
        SETTINGS_KEY_INT(POWERD_SET_AUTOLOCK_S, "autolock_s", 0, 0, 3600),
        SETTINGS_KEY_INT(POWERD_SET_ERASE_SUSPEND, "erase_suspend", 0, 0, 1),
};

const struct settings_ns powerd_settings_ns = {
        .name = "power",
        .id = SETTINGS_NS_POWER,
        .version = 1,
        .keys = keys,
        .n_keys = sizeof(keys) / sizeof(keys[0]),
};

const struct settings_key *powerd_setting_key(int id) {
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].id == id)
			return &keys[i];
	return NULL;
}
