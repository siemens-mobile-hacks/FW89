// SPDX-License-Identifier: MIT
/* Stand-ins for the apps the idle screen's softkeys open, for programs without the real ones. */
#include <fw89/fw89.h>

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, "Probe");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "probe", .build = build};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_definition fw89_app_music = {.id = "music",
        .name = "music.name",
        .icon = FW89_ICON_MUSIC_NOTES,
        .hidden_in_menu = true,
        .create = create};
const struct fw89_app_definition fw89_app_files = {.id = "files",
        .name = "files.name",
        .icon = FW89_ICON_FOLDER_SIMPLE,
        .hidden_in_menu = true,
        .create = create};
