/* SPDX-License-Identifier: MIT */
/* An app with a large icon that FW89 doesn't draw itself: it comes from the icons package. */
#include <fw89/fw89.h>
#include <fw89/package.h>

static void main_build(fw89_screen *s) {
	fw89_screen_set_empty_message(s, FW89_ICON_CALCULATOR, "", NULL);
}

static const struct fw89_screen_definition main_def = {.id = "main", .build = main_build};

static int large_create(fw89_app *app) {
	return fw89_screen_push(app, &main_def, NULL) ? 0 : -1;
}

const struct fw89_app_definition large_app = {
        .id = "large", .name = "Large", .icon = FW89_ICON_CALCULATOR, .create = large_create};
FW89_APP("large", "1.0", large_app);
