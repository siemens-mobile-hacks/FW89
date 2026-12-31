/* SPDX-License-Identifier: MIT */
/*
 * The image's stubs of the apps that are packages (FW89_PACKAGED_APPS, D131): what the menu, the
 * switcher and other apps need before the package is loaded. appmgr.c loads /app/bin/<id> when
 * a stub is opened and puts the package's definition in its place while it runs.
 */
#include <errno.h>

#include "ui/core.h"

int ui_package_create(fw89_app *app) {
	(void)app;
	return -ENOEXEC;
}

int ui_package_command(fw89_app *app, int argc, char *argv[]) {
	(void)app, (void)argc, (void)argv;
	return -1;
}

#define STUB(app_id, icon_, status_, hidden, cmd)                                                 \
	const struct fw89_app_definition fw89_pkg_##app_id = {.id = #app_id,                                \
	        .name = #app_id ".name",                                                           \
	        .status_line = status_,                                                                 \
	        .icon = icon_,                                                                     \
	        .create = ui_package_create,                                                       \
	        .hidden_in_menu = hidden,                                                             \
	        .console_command = cmd}

STUB(music, FW89_ICON_MUSIC_NOTES, "music.status", false, NULL);
STUB(agave, FW89_ICON_GLOBE, "agave.status", false, NULL);
STUB(j2me, FW89_ICON_COFFEE, "j2me.status", true, ui_package_command);
STUB(pictures, FW89_ICON_IMAGE, "pictures.status", true, ui_package_command);
STUB(video, FW89_ICON_FILM_STRIP, "video.status", true, ui_package_command);
STUB(viewer, FW89_ICON_FILE_TEXT, "viewer.status", true, ui_package_command);
STUB(pdfviewer, FW89_ICON_FILE_PDF, NULL, true, ui_package_command);
STUB(archives, FW89_ICON_FILE_ZIP, NULL, true, ui_package_command);
STUB(camera, FW89_ICON_CAMERA, NULL, false, NULL);
STUB(calculator, FW89_ICON_CALCULATOR, NULL, false, NULL);
STUB(notes, FW89_ICON_PENCIL_SIMPLE, NULL, false, NULL);
STUB(calendar, FW89_ICON_CALENDAR_BLANK, NULL, false, NULL);
STUB(converter, FW89_ICON_ARROWS_LEFT_RIGHT, NULL, false, NULL);
STUB(date_calc, FW89_ICON_CALENDAR_PLUS, NULL, false, NULL);
STUB(stopwatch, FW89_ICON_TIMER, NULL, false, NULL);
STUB(countdown, FW89_ICON_HOURGLASS, NULL, false, NULL);
STUB(alarm, FW89_ICON_ALARM, NULL, false, NULL);
STUB(world_time, FW89_ICON_GLOBE_HEMISPHERE_WEST, NULL, false, NULL);
STUB(gallery, FW89_ICON_IMAGES, NULL, false, NULL);
STUB(screenrec, FW89_ICON_FILM_STRIP, NULL, false, NULL);
STUB(recorder, FW89_ICON_MICROPHONE_STAGE, NULL, false, NULL);
STUB(disk_usage, FW89_ICON_FOLDER_OPEN, NULL, false, NULL);
