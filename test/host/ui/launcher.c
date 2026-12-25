/* SPDX-License-Identifier: MIT */
/* Launcher fixtures. Each app opens a single screen named probe. */
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <ui/core.h>

int module_start_command(fw89_app *app, int argc, char *argv[]); /* module_start.c */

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

/* A full-screen body, as a MIDlet's. Each step of a held key opens the screen named after it, so
 * that the path shows which steps came and in what order: probe, pressed, then released, or held
 * and let-go. */
static void raw_build(fw89_screen *s) {
	fw89_screen_style(s, FW89_SCREEN_FULLSCREEN);
}

static bool raw_key(fw89_screen *s, const struct fw89_key *key);

static const struct fw89_screen_def raw_defs[] = {
        {.id = "probe", .build = raw_build, .key = raw_key},
        {.id = "pressed", .build = raw_build, .key = raw_key},
        {.id = "released", .build = raw_build, .key = raw_key},
        {.id = "held", .build = raw_build, .key = raw_key},
        {.id = "let-go", .build = raw_build, .key = raw_key}};
static unsigned raw_at;

static bool raw_key(fw89_screen *s, const struct fw89_key *key) {
	static const struct {
		uint8_t from, type, to;
	} steps[] = {{0, FW89_KEY_PRESS, 1}, {1, FW89_KEY_RELEASE, 2}, {1, FW89_KEY_LONG, 3},
	        {3, FW89_KEY_RELEASE, 4}};
	if (key->role != FW89_ROLE_NONE)
		return probe_key(s, key);
	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
		if (steps[i].from == raw_at && steps[i].type == key->type) {
			raw_at = steps[i].to;
			fw89_screen_push(fw89_screen_app(s), &raw_defs[raw_at], NULL);
			break;
		}
	return true;
}

static int raw_create(fw89_app *app) {
	raw_at = 0;
	return fw89_screen_push(app, &raw_defs[0], NULL) ? 0 : -1;
}

/* A program in the place of an app of the image that can't be loaded: the caller shows why. */
static int start_command(fw89_app *app, int argc, char *argv[]) {
	char why[160];
	(void)app, (void)argc, (void)argv;
	memset(why, 'x', sizeof(why));
	int err = fw89_app_start_file("/app/bin/cellmon.elf", NULL, why, sizeof(why));
	bool said = memchr(why, '\0', sizeof(why)) && !strncmp(why, "cellmon: ", 9);
	if (err < 0 && said)
		return 0;
	printf("start: FAIL %d %.*s\n", err, (int)sizeof(why), why);
	return -1;
}

/* Soft keys: a long label is cut only for the centre icon or for the other label. */
static int softkeys_command(fw89_app *app, int argc, char *argv[]) {
	static const struct {
		const char *left, *right;
		uint16_t icon;
		bool cut;
	} cases[] = {
	        {"Установить", "Отмена", FW89_ICON_NONE, false},
	        {"Извлечь", "Назад", FW89_ICON_NONE, false},
	        {"OK", "Воспроизвести", FW89_ICON_NONE, false},
	        {"", "Воспроизвести", FW89_ICON_NONE, false},
	        {"Извл. всё", "Отмена", FW89_ICON_FOLDER_OPEN, false},
	        {"Воспроизвести всё", "Воспроизвести всё", FW89_ICON_NONE, true},
	};
	(void)app, (void)argc, (void)argv;
	int bad = 0;
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		/* Made with an icon, as a list's keys may be before a dialog covers them. */
		lv_obj_t *bar = ui_softkeys_create(lv_layer_top(), "OK", FW89_ICON_CHECK, "OK");
		ui_softkeys_set(bar, cases[i].left, cases[i].icon, cases[i].right);
		lv_obj_update_layout(bar);
		const char *text[] = {cases[i].left, cases[i].right};
		bool cut = false;
		for (int k = 0; k < 2; k++) {
			lv_obj_t *label = lv_obj_get_child(bar, k * 2);
			lv_point_t size;
			lv_text_get_size(&size, text[k], ui_font(UI_T_CAPTION_STRONG), 0, 0, LV_COORD_MAX,
			        LV_TEXT_FLAG_NONE);
			cut |= lv_obj_get_width(label) < size.x;
			if (lv_obj_get_x(label) < 0 ||
			        lv_obj_get_x(label) + lv_obj_get_width(label) > UI_SCREEN_W)
				bad++;
		}
		if (cut != cases[i].cut) {
			printf("softkeys: FAIL %s | %s\n", text[0], text[1]);
			bad++;
		}
		lv_obj_delete(bar);
	}
	return bad ? -1 : 0;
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
        .create = probe_create, .command = module_start_command, .menu_hidden = false};
const struct fw89_app_def fw89_app_terminal = {
        .id = "terminal", .name = "terminal.name", .icon = FW89_ICON_CARET_RIGHT,
        .create = probe_create, .command = start_command, .menu_hidden = false};
const struct fw89_app_def fw89_app_j2me = {
        .id = "j2me", .name = "j2me.name", .icon = FW89_ICON_CARDS,
        .create = raw_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_music = {
        .id = "music", .name = "music.name", .icon = FW89_ICON_MUSIC_NOTES,
        .create = probe_create, .menu_hidden = false};
const struct fw89_app_def fw89_app_files = {
        .id = "files", .name = "files.name", .icon = FW89_ICON_FOLDER_SIMPLE,
        .create = probe_create, .command = softkeys_command, .menu_hidden = false};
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
