/* SPDX-License-Identifier: MIT */
/* Launcher fixtures. Each app opens a single screen named probe. */
#include <fw89/fw89.h>

static void probe_build(fw89_screen *s) {
	fw89_title(s, "Probe");
}

/* Exercise dispatch after a callback closes its own screen but returns unhandled.
 * The launcher's soft-right steps must pop only the probe and return to the menu. */
static bool probe_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type == FW89_KEY_PRESS && key->role == FW89_ROLE_SOFT_RIGHT)
		fw89_screen_pop(s);
	return false;
}

static int probe_create(fw89_app *app) {
	static const struct fw89_screen_def def = {.id = "probe", .build = probe_build, .key = probe_key};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_def fw89_app_browser = {
        .id = "browser", .name = "browser.name", .icon = FW89_ICON_GLOBE,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_messages = {
        .id = "messages", .name = "messages.name", .icon = FW89_ICON_FILE_TEXT,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_terminal = {
        .id = "terminal", .name = "terminal.name", .icon = FW89_ICON_CARET_RIGHT,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_j2me = {
        .id = "j2me", .name = "j2me.name", .icon = FW89_ICON_CARDS,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_music = {
        .id = "music", .name = "music.name", .icon = FW89_ICON_MUSIC_NOTES,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_files = {
        .id = "files", .name = "files.name", .icon = FW89_ICON_FOLDER_SIMPLE,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_settings = {
        .id = "settings", .name = "settings.name", .icon = FW89_ICON_GEAR_SIX,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_about = {
        .id = "about", .name = "about.name", .icon = FW89_ICON_DEVICE_MOBILE,
        .create = probe_create, .menu_hidden = true};
const struct fw89_app_def fw89_app_simmenu = {
        .id = "simmenu", .name = "simmenu.name", .icon = FW89_ICON_SIM_CARD,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_cellmon = {
        .id = "cellmon", .name = "cellmon.name", .icon = FW89_ICON_DEVICE_MOBILE,
        .create = probe_create, .menu_hidden = true};
const struct fw89_app_def fw89_app_camera = {
        .id = "camera", .name = "camera.name", .icon = FW89_ICON_FILE_IMAGE,
        .create = probe_create};
