/* SPDX-License-Identifier: MIT */
/*
 * UI demo (debug builds only): every widget and overlay of the UI framework on made-up data, for
 * the golden tests (test/ui/uidemo.walk) and for looking at the UI on a phone. Uses only the SDK.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/app.h>
#include <fw89/ui.h>

#define NAME_MAX_LEN 64

struct demo_file {
	char name[NAME_MAX_LEN];
	const char *size;
	uint16_t icon;
	bool dir;
};

struct demo {
	struct demo_file files[12];
	unsigned nfiles;
	unsigned rename_index;
	unsigned copy_step;
	uint8_t media, tones, bright;
	bool clicks, shuffle;
	unsigned backlight;
};

static struct demo demo;

static const struct demo_file initial_files[] = {
        {"Albums", NULL, FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL, true},
        {"Подкасты", NULL, FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL, true},
        {"cover.jpg", "88 KB", FW89_ICON_FILE_IMAGE, false},
        {"Massive Attack – Teardrop.mp3", "10.1 MB", FW89_ICON_FILE_AUDIO, false},
        {"Road trip.m3u", "612 B", FW89_ICON_PLAYLIST, false},
        {"Земфира – Хочешь.mp3", "7.3 MB", FW89_ICON_FILE_AUDIO, false},
        {"宇多田ヒカル – 花束を君に.mp3", "9.0 MB", FW89_ICON_FILE_AUDIO, false},
        {"방탄소년단 – 봄날.m4a", "5.4 MB", FW89_ICON_FILE_AUDIO, false},
        {"notes.txt", "2 KB", FW89_ICON_FILE_TEXT, false},
        {"Björk – Jóga.ogg", "6.2 MB", FW89_ICON_FILE_AUDIO, false},
};

static const struct fw89_screen_def folder_def, settings_def, controls_def, scripts_def, text_def,
        empty_def;

/* --- Index ---------------------------------------------------------------------------------- */

static const struct {
	const char *label, *sub;
	uint16_t icon;
	const struct fw89_screen_def *def;
} entries[] = {
        {"uidemo.folder", "uidemo.folder_sub", FW89_ICON_FOLDER_SIMPLE, &folder_def},
        {"uidemo.settings", "uidemo.settings_sub", FW89_ICON_GEAR_SIX, &settings_def},
        {"uidemo.controls", "uidemo.controls_sub", FW89_ICON_EQUALIZER, &controls_def},
        {"uidemo.scripts", "uidemo.scripts_sub", FW89_ICON_GLOBE, &scripts_def},
        {"uidemo.text", "uidemo.text_sub", FW89_ICON_SCROLL, &text_def},
        {"uidemo.empty", "uidemo.empty_sub", FW89_ICON_FOLDER_OPEN, &empty_def},
};
#define N_ENTRIES (sizeof(entries) / sizeof(entries[0]))

static void index_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->icon = entries[i].icon;
	r->label = fw89_tr(entries[i].label);
	r->sub = fw89_tr(entries[i].sub);
	r->tail = FW89_TAIL_NEXT;
}

static void index_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("uidemo.name"));
	fw89_list(s, N_ENTRIES, FW89_ROW_DOUBLE, index_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void index_activate(fw89_screen *s, unsigned row) {
	fw89_screen_push(fw89_screen_app(s), entries[row].def, NULL);
}

static const struct fw89_screen_def index_def = {
        .id = "index", .build = index_build, .activate = index_activate};

/* --- Folder: rows of data, the options sheet, dialogs, progress, the editor ----------------- */

static void folder_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	const struct demo_file *f = &demo.files[i];
	r->icon = f->icon;
	r->label = f->name;
	r->flags = FW89_ROW_DATA | (f->dir ? FW89_ROW_ACCENT : 0);
	if (f->dir) {
		r->kind = FW89_ROW_SINGLE;
		r->tail = FW89_TAIL_NEXT;
	} else {
		r->kind = FW89_ROW_DOUBLE;
		r->sub = f->size;
	}
}

static const char *const option_keys[] = {"uidemo.play", "uidemo.copy", "uidemo.move",
        "uidemo.delete", "uidemo.rename", "uidemo.info", "uidemo.new_folder"};
enum { OPT_PLAY, OPT_COPY, OPT_MOVE, OPT_DELETE, OPT_RENAME, OPT_INFO, OPT_NEW_FOLDER, OPT_COUNT };

static void copy_update(fw89_screen *s) {
	static const char *const items[] = {"cover.jpg", "Massive Attack – Teardrop.mp3", "Road trip.m3u"};
	static const char *const bytes[] = {"0.1 MB / 10.8 MB", "4.6 MB / 10.8 MB", "10.8 MB / 10.8 MB"};
	static const unsigned pct[] = {1, 43, 100};
	char counts[32];
	unsigned i = demo.copy_step;
	/* "{i} of {n}" */
	const char *f = fw89_tr("uidemo.of");
	size_t o = 0;
	for (; *f && o + 4 < sizeof(counts); f++) {
		if (!strncmp(f, "{i}", 3) || !strncmp(f, "{n}", 3)) {
			counts[o++] = (char)('0' + (f[1] == 'i' ? i + 1 : 3));
			f += 2;
		} else {
			counts[o++] = *f;
		}
	}
	counts[o] = '\0';
	fw89_progress_update(s, items[i], counts, pct[i], bytes[i]);
}

static void copy_cancelled(fw89_screen *s) {
	(void)s;
	fw89_toast(fw89_tr("uidemo.stopped"), FW89_ICON_X);
}

static void delete_done(fw89_screen *s, bool left) {
	if (!left)
		return;
	unsigned f = fw89_list_focus(s);
	memmove(&demo.files[f], &demo.files[f + 1], (demo.nfiles - f - 1) * sizeof(demo.files[0]));
	demo.nfiles--;
	fw89_list(s, demo.nfiles, -1, folder_row, f);
	fw89_toast(fw89_tr("uidemo.deleted"), FW89_ICON_TRASH);
}

static bool taken(const char *name, int except) {
	for (unsigned i = 0; i < demo.nfiles; i++)
		if ((int)i != except && !strcmp(demo.files[i].name, name))
			return true;
	return false;
}

static bool rename_done(fw89_screen *s, const char *text, const char **why) {
	(void)s;
	struct demo_file *f = &demo.files[demo.rename_index];
	const char *ext = f->dir ? NULL : strrchr(f->name, '.');
	size_t n = strlen(text) - (ext ? strlen(ext) : 0);
	if (n == 0) {
		*why = fw89_tr("uidemo.name_empty");
		return false;
	}
	if (taken(text, (int)demo.rename_index)) {
		*why = fw89_tr("uidemo.name_taken");
		return false;
	}
	snprintf(f->name, sizeof(f->name), "%s", text);
	fw89_toast(fw89_tr("uidemo.renamed"), FW89_ICON_CHECK_CIRCLE);
	return true;
}

static bool new_folder_done(fw89_screen *s, const char *text, const char **why) {
	(void)s;
	if (!text[0]) {
		*why = fw89_tr("uidemo.name_empty");
		return false;
	}
	if (taken(text, -1)) {
		*why = fw89_tr("uidemo.name_taken");
		return false;
	}
	if (demo.nfiles < sizeof(demo.files) / sizeof(demo.files[0])) {
		memmove(&demo.files[1], &demo.files[0], demo.nfiles * sizeof(demo.files[0]));
		demo.nfiles++;
		demo.files[0] = (struct demo_file){.icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL, .dir = true};
		snprintf(demo.files[0].name, sizeof(demo.files[0].name), "%s", text);
	}
	return true;
}

static void option_chosen(fw89_screen *s, int index) {
	struct demo_file *f = &demo.files[fw89_list_focus(s)];
	char base[NAME_MAX_LEN];
	switch (index) {
		case OPT_COPY:
		case OPT_MOVE:
			demo.copy_step = 1;
			fw89_progress_show(s, index == OPT_COPY ? FW89_ICON_COPY : FW89_ICON_ARROW_RIGHT,
			        fw89_tr("uidemo.copying"), copy_cancelled);
			copy_update(s);
			break;
		case OPT_DELETE: {
			struct fw89_dialog d = {.icon = FW89_ICON_TRASH, .tone = FW89_TONE_DANGER,
			        .title = fw89_tr("uidemo.delete_file"), .name = f->name, .meta = f->size,
			        .text = fw89_tr("uidemo.cant_undo"), .left = fw89_tr("uidemo.delete"),
			        .right = fw89_tr("ui.cancel"), .done = delete_done};
			fw89_dialog_show(s, &d);
			break;
		}
		case OPT_RENAME: {
			const char *ext = f->dir ? NULL : strrchr(f->name, '.');
			size_t n = ext ? (size_t)(ext - f->name) : strlen(f->name);
			snprintf(base, sizeof(base), "%.*s", (int)n, f->name);
			demo.rename_index = fw89_list_focus(s);
			struct fw89_editor_def e = {.title = fw89_tr("uidemo.rename_title"), .text = base,
			        .ext = ext ? ext : "", .max = 255, .fat_name = true, .done = rename_done};
			fw89_editor_push(fw89_screen_app(s), &e, NULL);
			break;
		}
		case OPT_NEW_FOLDER: {
			struct fw89_editor_def e = {.title = fw89_tr("uidemo.new_folder"),
			        .text = fw89_tr("uidemo.new_folder"), .ext = "", .max = 255, .fat_name = true,
			        .done = new_folder_done};
			fw89_editor_push(fw89_screen_app(s), &e, NULL);
			break;
		}
		case OPT_PLAY:
		case OPT_INFO:
			fw89_toast(fw89_tr("uidemo.no_viewer"), FW89_ICON_INFO);
			break;
		default:
			break;
	}
}

static void folder_build(fw89_screen *s) {
	fw89_title_data(s, fw89_tr("uidemo.music"));
	if (!demo.nfiles) {
		fw89_empty(s, FW89_ICON_FOLDER_OPEN, fw89_tr("uidemo.folder_empty"),
		        fw89_tr("uidemo.folder_empty_hint"));
		fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_list(s, demo.nfiles, -1, folder_row, 2);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool folder_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_RIGHT && demo.copy_step < 2) {
		/* Advances the progress dialog by hand (only reached while it is open). */
		demo.copy_step++;
		copy_update(s);
		return true;
	}
	if (k->role == FW89_ROLE_RIGHT && demo.copy_step == 2) {
		char buf[48];
		demo.copy_step = 0;
		fw89_progress_close(s);
		fw89_toast(fw89_trn("uidemo.files_copied", 3, buf, sizeof(buf)), FW89_ICON_CHECK_CIRCLE);
		return true;
	}
	if (k->role == FW89_ROLE_SOFT_LEFT) {
		const char *items[OPT_COUNT];
		for (unsigned i = 0; i < OPT_COUNT; i++)
			items[i] = fw89_tr(option_keys[i]);
		fw89_sheet(s, fw89_tr("ui.options"), items, OPT_COUNT, 0, option_chosen);
		return true;
	}
	return false;
}

static void folder_activate(fw89_screen *s, unsigned row) {
	(void)s;
	(void)row;
	fw89_toast(fw89_tr("uidemo.no_viewer"), FW89_ICON_INFO);
}

static const char *folder_where(fw89_screen *s) {
	(void)s;
	return fw89_tr("uidemo.music");
}

static const struct fw89_screen_def folder_def = {.id = "folder", .build = folder_build,
        .key = folder_key, .activate = folder_activate, .where = folder_where};

/* --- Settings rows: icons, values, sections, the scroll bar --------------------------------- */

static const struct {
	uint8_t kind;
	uint16_t icon;
	const char *label, *sub;
} settings[] = {
        {FW89_ROW_SECTION, FW89_ICON_NONE, "uidemo.general", NULL},
        {FW89_ROW_DOUBLE, FW89_ICON_SPEAKER_HIGH, "uidemo.sound", "uidemo.sound_sub"},
        {FW89_ROW_DOUBLE, FW89_ICON_SUN, "uidemo.display", "uidemo.display_sub"},
        {FW89_ROW_DOUBLE, FW89_ICON_CLOCK, "uidemo.date_time", NULL},
        {FW89_ROW_DOUBLE, FW89_ICON_GLOBE, "uidemo.language", NULL},
        {FW89_ROW_DOUBLE, FW89_ICON_LOCK_SIMPLE, "uidemo.keypad_lock", "uidemo.keypad_lock_sub"},
        {FW89_ROW_SECTION, FW89_ICON_NONE, "uidemo.phone", NULL},
        {FW89_ROW_DOUBLE, FW89_ICON_INFO, "uidemo.about", NULL},
        {FW89_ROW_SINGLE, FW89_ICON_SCROLL, "uidemo.licence", NULL},
};
#define N_SETTINGS (sizeof(settings) / sizeof(settings[0]))

static void settings_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->kind = settings[i].kind;
	r->icon = settings[i].icon;
	r->label = fw89_tr(settings[i].label);
	if (settings[i].sub)
		r->sub = fw89_tr(settings[i].sub);
	else if (!strcmp(settings[i].label, "uidemo.date_time"))
		r->sub = "06.12.2026 · 14:41";
	else if (!strcmp(settings[i].label, "uidemo.language"))
		r->sub = fw89_tr("meta.name");
	else if (!strcmp(settings[i].label, "uidemo.about"))
		r->sub = "FW89 0.1.0-dev";
	if (r->kind == FW89_ROW_SINGLE)
		r->tail = FW89_TAIL_NEXT;
}

static void settings_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("uidemo.settings_title"));
	fw89_list(s, N_SETTINGS, -1, settings_row, 1);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void settings_activate(fw89_screen *s, unsigned row) {
	if (!strcmp(settings[row].label, "uidemo.licence"))
		fw89_screen_push(fw89_screen_app(s), &text_def, NULL);
}

static const struct fw89_screen_def settings_def = {
        .id = "settings", .build = settings_build, .activate = settings_activate};

/* --- Controls: sliders, toggles, radio buttons, values -------------------------------------- */

enum { C_MEDIA, C_TONES, C_BRIGHT, C_CLICKS, C_SHUFFLE, C_SECTION, C_BL15, C_BL30, C_BL60, C_COUNT };

static void controls_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	static char v[3][4];
	switch (i) {
		case C_MEDIA:
		case C_TONES:
		case C_BRIGHT: {
			uint8_t lv = i == C_MEDIA ? demo.media : i == C_TONES ? demo.tones : demo.bright;
			snprintf(v[i], sizeof(v[i]), "%u", lv);
			r->kind = FW89_ROW_SLIDER;
			r->label = fw89_tr(i == C_MEDIA ? "uidemo.media" : i == C_TONES ? "uidemo.tones"
			                                                              : "uidemo.brightness");
			r->value = v[i];
			r->level = lv;
			r->max = i == C_BRIGHT ? 5 : 15;
			break;
		}
		case C_CLICKS:
		case C_SHUFFLE:
			r->label = fw89_tr(i == C_CLICKS ? "uidemo.key_clicks" : "uidemo.shuffle");
			r->tail = FW89_TAIL_TOGGLE;
			r->on = i == C_CLICKS ? demo.clicks : demo.shuffle;
			break;
		case C_SECTION:
			r->kind = FW89_ROW_SECTION;
			r->label = fw89_tr("uidemo.backlight");
			break;
		default:
			r->label = i == C_BL15 ? "15 s" : i == C_BL30 ? "30 s" : "1 min";
			r->tail = FW89_TAIL_RADIO;
			r->on = demo.backlight == i - C_BL15;
			break;
	}
}

static void controls_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("uidemo.controls"));
	fw89_list(s, C_COUNT, -1, controls_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static bool controls_key(fw89_screen *s, const struct fw89_key *k) {
	unsigned f = fw89_list_focus(s);
	if ((k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT) || f > C_BRIGHT ||
	        (k->role != FW89_ROLE_LEFT && k->role != FW89_ROLE_RIGHT))
		return false;
	uint8_t *lv = f == C_MEDIA ? &demo.media : f == C_TONES ? &demo.tones : &demo.bright;
	uint8_t max = f == C_BRIGHT ? 5 : 15;
	if (k->role == FW89_ROLE_LEFT && *lv > 0)
		(*lv)--;
	else if (k->role == FW89_ROLE_RIGHT && *lv < max)
		(*lv)++;
	fw89_list_set_focus(s, f);
	return true;
}

static void controls_activate(fw89_screen *s, unsigned row) {
	if (row == C_CLICKS)
		demo.clicks = !demo.clicks;
	else if (row == C_SHUFFLE)
		demo.shuffle = !demo.shuffle;
	else if (row >= C_BL15)
		demo.backlight = row - C_BL15;
	fw89_list_set_focus(s, row);
}

static const struct fw89_screen_def controls_def = {.id = "controls", .build = controls_build,
        .key = controls_key, .activate = controls_activate};

/* --- Scripts: the font ranges and BiDi ------------------------------------------------------ */

static const struct {
	const char *label, *text;
} scripts[] = {
        {"uidemo.latin", "Ærøskøbing, Łódź, Grüße, façade"},
        {"uidemo.greek", "Γειά σου, κόσμε"},
        {"uidemo.cyrillic", "Съешь же ещё этих булок"},
        {"uidemo.hebrew", "שלום עולם"},
        {"uidemo.arabic", "مرحبا بالعالم"},
        {"uidemo.japanese", "こんにちは、日本語の歌"},
        {"uidemo.korean", "안녕하세요 세계"},
};
#define N_SCRIPTS (sizeof(scripts) / sizeof(scripts[0]))

static void scripts_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = fw89_tr(scripts[i].label);
	r->sub = scripts[i].text;
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
}

static void scripts_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("uidemo.scripts"));
	fw89_list(s, N_SCRIPTS, FW89_ROW_DOUBLE, scripts_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def scripts_def = {.id = "scripts", .build = scripts_build};

/* --- Text and empty state ------------------------------------------------------------------- */

static const char mit[] =
        "LVGL\nMIT\nCopyright (c) 2021 LVGL Kft\n\n"
        "Permission is hereby granted, free of charge, to any person obtaining a copy of this "
        "software and associated documentation files (the \"Software\"), to deal in the Software "
        "without restriction, including without limitation the rights to use, copy, modify, "
        "merge, publish, distribute, sublicense, and/or sell copies of the Software, and to "
        "permit persons to whom the Software is furnished to do so, subject to the following "
        "conditions:\n\nThe above copyright notice and this permission notice shall be included "
        "in all copies or substantial portions of the Software.\n\nTHE SOFTWARE IS PROVIDED \"AS "
        "IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE "
        "WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.";

static void text_build(fw89_screen *s) {
	fw89_title_data(s, "LVGL");
	fw89_textview(s, mit);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def text_def = {.id = "text", .build = text_build};

static void empty_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("uidemo.empty"));
	fw89_empty(s, FW89_ICON_FOLDER_OPEN, fw89_tr("uidemo.folder_empty"),
	        fw89_tr("uidemo.folder_empty_hint"));
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def empty_def = {.id = "empty", .build = empty_build};

/* --- The app -------------------------------------------------------------------------------- */

static int uidemo_create(fw89_app *app) {
	memset(&demo, 0, sizeof(demo));
	memcpy(demo.files, initial_files, sizeof(initial_files));
	demo.nfiles = sizeof(initial_files) / sizeof(initial_files[0]);
	demo.media = 9;
	demo.tones = 4;
	demo.bright = 4;
	demo.clicks = true;
	demo.backlight = 1;
	fw89_screen_push(app, &index_def, NULL);
	return 0;
}

const struct fw89_app_def fw89_app_uidemo = {
        .id = "uidemo",
        .name = "uidemo.name",
        .status = "uidemo.status",
        .icon = FW89_ICON_SQUARES_FOUR,
        .create = uidemo_create,
};
