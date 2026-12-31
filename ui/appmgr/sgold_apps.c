/* SPDX-License-Identifier: MIT */
/* The compact shell keeps menu positions visible while the services are absent. */
#include <errno.h>
#include <stdio.h>
#include <platform/board.h>
#include "ui/build.h"
#include "ui/core.h"

static void info_build(fw89_screen *screen) {
	fw89_screen_set_title(screen, ui_tr("settings.about"));
	struct platform_board_device device;
	static char label[32];
	platform_board_device(&device);
	snprintf(label, sizeof(label), "%s • %s", device.model, device.chip);
	fw89_screen_set_empty_message(screen, FW89_ICON_INFO, label, ui_build_commit);
	fw89_screen_set_softkeys(screen, NULL, FW89_ICON_NONE, ui_tr("ui.back"));
}

static int info_create(fw89_app *app) {
	static const struct fw89_screen_definition info = {.id = "info", .build = info_build};
	return fw89_screen_push(app, &info, NULL) ? 0 : -ENOMEM;
}

#define ENTRY(id_, name_, icon_) \
	&(const struct fw89_app_definition){.id = id_, .name = name_, .icon = FW89_ICON_##icon_}

const struct fw89_app_definition *const fw89_app_table[] = {
        &(const struct fw89_app_definition){.id = "about", .name = "settings.about",
                .icon = FW89_ICON_INFO, .create = info_create},
        ENTRY("music", "music.name", MUSIC_NOTES),
        ENTRY("files", "files.name", FOLDER_SIMPLE),
        ENTRY("apps", "apps.name", SQUARES_FOUR),
        ENTRY("terminal", "terminal.name", CARET_RIGHT),
        ENTRY("settings", "settings.name", GEAR_SIX),
        ENTRY("pictures", "pictures.name", FILE_IMAGE),
        ENTRY("video", "video.name", PLAY),
        NULL};
UI_APP_TABLE_FITS;
