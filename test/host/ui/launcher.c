/* SPDX-License-Identifier: MIT */
/* Launcher fixtures. Each app opens a single screen named probe. */
#include <fw89/system/program.h>
#include <fw89/system/app.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>
#include <ui/core.h>

int module_start_command(fw89_app *app, int argc, char *argv[]); /* module_start.c */
void runner_note(const char *text); /* runner.c */

static void probe_build(fw89_screen *s) {
	fw89_screen_set_title(s, "Probe");
}

/* Exercise dispatch after a callback closes its own screen but returns unhandled.
 * The launcher's soft-right steps must pop only the probe and return to the menu. */
static bool probe_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type == FW89_KEY_PRESS && key->role == FW89_KEY_ROLE_SOFT_RIGHT)
		fw89_screen_pop(s);
	return false;
}

/* Apps that start each other with an argument, by the menu's digits, and show it on the one screen
 * they have, as Pictures does. The last two go on in the background, as Music does. What a held key
 * repeats there is told to "saw". */
static bool link_key(fw89_screen *s, const struct fw89_key *key) {
	const char *to = key->code == FW89_KEY_CODE_0       ? "files"
	                 : key->code == FW89_KEY_CODE_0 + 3 ? "agave"
	                 : key->code == FW89_KEY_CODE_0 + 8 ? "music"
	                 : key->code == FW89_KEY_CODE_0 + 9 ? "settings"
	                                                 : NULL;
	(void)s;
	if (key->type == FW89_KEY_REPEAT && key->role == FW89_KEY_ROLE_DOWN)
		runner_note("repeat down");
	if (key->type == FW89_KEY_REPEAT && key->role == FW89_KEY_ROLE_UP)
		runner_note("repeat up");
	if (key->type == FW89_KEY_PRESS && to)
		return !fw89_app_start(to, key->code >= FW89_KEY_CODE_0 + 8 ? "keep" : "again");
	return false;
}

static int link_create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "probe", .build = probe_build, .key = link_key};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

/* A path that the shell opens is told to "saw". */
static void link_open(fw89_app *app, const char *arg) {
	char text[48];
	if (!strcmp(arg, "keep"))
		fw89_app_set_keep_running(app, true);
	if (arg[0] == '/') {
		snprintf(text, sizeof(text), "open %s %s", fw89_app_get_definition(app)->id, arg);
		runner_note(text);
	}
}

/* A full-screen body, as a MIDlet's. Each step of a held key opens the screen named after it, so
 * that the path shows which steps came and in what order: probe, pressed, then released, or held
 * and let-go. */
static void raw_build(fw89_screen *s) {
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_FULL_SCREEN);
}

static bool raw_key(fw89_screen *s, const struct fw89_key *key);

static const struct fw89_screen_definition raw_defs[] = {
        {.id = "probe", .build = raw_build, .key = raw_key},
        {.id = "pressed", .build = raw_build, .key = raw_key},
        {.id = "released", .build = raw_build, .key = raw_key},
        {.id = "held", .build = raw_build, .key = raw_key},
        {.id = "let-go", .build = raw_build, .key = raw_key}};
static unsigned raw_at;

static bool raw_key(fw89_screen *s, const struct fw89_key *key) {
	static const struct {
		uint8_t from, type, to;
	} steps[] = {{0, FW89_KEY_PRESS, 1}, {1, FW89_KEY_RELEASE, 2}, {1, FW89_KEY_LONG_PRESS, 3},
	        {3, FW89_KEY_RELEASE, 4}};
	if (key->role != FW89_KEY_ROLE_NONE)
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
	int err = fw89_app_start_from_file("/app/bin/cellmon.elf", NULL, why, sizeof(why));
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
	static const struct fw89_screen_definition def = {.id = "probe", .build = probe_build, .key = probe_key};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

/* Texts too long for the screen: a list, and on Centre a panel, whose other text (1) and title (2)
 * the digits change. */
#define LONG " is a name that is far too long for one line of a small phone's screen"

static fw89_element title_el, time_el;

static void panel_build(fw89_screen *s) {
	fw89_screen_set_panel(s, FW89_GAP_S);
	title_el = fw89_panel_add_text(s, FW89_ELEMENT_ROOT, FW89_ELEMENT_FILL | FW89_ELEMENT_SCROLLS, FW89_TEXT_BODY,
	        FW89_COLOR_TEXT, "Song" LONG);
	time_el = fw89_panel_add_text(s, FW89_ELEMENT_ROOT, FW89_ELEMENT_FILL | FW89_ELEMENT_SCROLLS, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT, "0:01");
}

static bool panel_key(fw89_screen *s, const struct fw89_key *key) {
	if (key->type != FW89_KEY_PRESS)
		return false;
	if (key->code == FW89_KEY_CODE_0 + 1) {
		fw89_element_set_text(s, title_el, "Song" LONG);
		fw89_element_set_text(s, time_el, "0:02");
	} else if (key->code == FW89_KEY_CODE_0 + 2) {
		fw89_element_set_text(s, title_el, "Next" LONG);
	} else if (key->code == FW89_KEY_CODE_0 + 3) {
		fw89_element_set_text(s, title_el, "Short");
	} else {
		return false;
	}
	return true;
}

static void name_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const names[] = {"First" LONG, "Second", "Third" LONG};
	(void)s;
	r->label = names[i];
	r->label_scrolls = true;
}

static void names_build(fw89_screen *s) {
	fw89_screen_set_list(s, 3, FW89_ROW_SINGLE, name_row, 0);
}

static bool names_key(fw89_screen *s, const struct fw89_key *key) {
	static const struct fw89_screen_definition panel = {
	        .id = "panel", .build = panel_build, .key = panel_key};
	return key->type == FW89_KEY_PRESS && key->role == FW89_KEY_ROLE_CENTER &&
	       fw89_screen_push(fw89_screen_app(s), &panel, NULL);
}

static int names_create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "names", .build = names_build, .key = names_key};
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

/* "ui cellmon" opens it. */
static int names_command(fw89_app *app, int argc, char *argv[]) {
	(void)app, (void)argc, (void)argv;
	return 0;
}

const struct fw89_app_definition fw89_app_agave = {
        .id = "agave", .name = "agave.name", .icon = FW89_ICON_GLOBE,
        .create = link_create, .open = link_open, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_messages = {
        .id = "messages", .name = "messages.name", .icon = FW89_ICON_FILE_TEXT,
        .create = probe_create, .console_command = module_start_command, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_terminal = {
        .id = "terminal", .name = "terminal.name", .icon = FW89_ICON_CARET_RIGHT,
        .create = probe_create, .console_command = start_command, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_market = {
        .id = "market", .name = "market.name", .icon = FW89_ICON_TAG,
        .create = probe_create, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_apps = {
        .id = "apps", .name = "apps.name", .icon = FW89_ICON_SQUARES_FOUR,
        .create = raw_create, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_music = {
        .id = "music", .name = "music.name", .icon = FW89_ICON_MUSIC_NOTES,
        .create = link_create, .open = link_open, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_files = {
        .id = "files", .name = "files.name", .icon = FW89_ICON_FOLDER_SIMPLE,
        .create = link_create, .open = link_open, .console_command = softkeys_command,
        .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_settings = {
        .id = "settings", .name = "settings.name", .icon = FW89_ICON_GEAR_SIX,
        .create = link_create, .open = link_open, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_about = {
        .id = "about", .name = "about.name", .icon = FW89_ICON_DEVICE_MOBILE,
        .create = probe_create, .hidden_in_menu = true};
const struct fw89_app_definition fw89_app_simmenu = {
        .id = "simmenu", .name = "simmenu.name", .icon = FW89_ICON_SIM_CARD,
        .create = probe_create, .hidden_in_menu = false};
const struct fw89_app_definition fw89_app_cellmon = {
        .id = "cellmon", .name = "cellmon.name", .icon = FW89_ICON_DEVICE_MOBILE,
        .create = names_create, .console_command = names_command, .hidden_in_menu = true};
const struct fw89_app_definition fw89_app_camera = {
        .id = "camera", .name = "camera.name", .icon = FW89_ICON_FILE_IMAGE,
        .create = probe_create};
