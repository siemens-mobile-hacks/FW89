/* SPDX-License-Identifier: MIT */
/* The W2182 capture path is unavailable. Only the sensor-independent
 * preferences can be set until a bridge driver supplies still sizes. */
#include <errno.h>
#include "prefs.h"

static void build(fw89_screen *s) {
	fw89_title(s, fw89_tr("camera.name"));
	fw89_empty(s, FW89_ICON_WARNING, fw89_tr("camera.unavailable"), NULL);
	fw89_softkeys(s, fw89_tr("camera.settings"), FW89_ICON_NONE, fw89_tr("ui.back"));
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->role != FW89_ROLE_SOFT_LEFT || k->type != FW89_KEY_PRESS)
		return false;
	fw89_app *app = fw89_screen_app(s);
	camera_prefs_push(app, fw89_app_data(app), NULL, NULL);
	return true;
}
static const struct fw89_screen_def def = {.id = "viewfinder", .build = build, .key = key};
static int create(fw89_app *app) {
	fw89_settings *st = camera_prefs_open();
	if (!st)
		return -EIO;
	if (!fw89_screen_push(app, &def, NULL)) {
		fw89_settings_close(st);
		return -ENOMEM;
	}
	fw89_app_set_data(app, st);
	return 0;
}
static void destroy(fw89_app *app) {
	if (fw89_app_data(app))
		fw89_settings_close(fw89_app_data(app));
}
const struct fw89_app_def fw89_app_camera = {.id = "camera",
        .name = "camera.name",
        .icon = FW89_ICON_FILE_IMAGE,
        .create = create,
        .destroy = destroy};
