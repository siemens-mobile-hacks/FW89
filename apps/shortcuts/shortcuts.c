/* SPDX-License-Identifier: MIT */
/* Settings, Shortcuts (doc/ui/README.md, "Shortcuts"): the speed dial keys (speed.c), the idle
   screen's softkeys and the main menu's places. The menu itself opens the picker for one of its
   places with "change:PLACE". */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/target_pick.h>

#include "shortcuts.h"

#ifdef FW89_NO_PHONE
#define SPEED_DIAL 0
#else
#define SPEED_DIAL 1
#endif

static unsigned selected; /* a place */

static bool softkey(unsigned place) {
	return place >= FW89_MENU_PLACES;
}

/* --- The menu's places and the softkeys -------------------------------------------------------- */

static const struct fw89_screen_definition idle_def, menu_def;

static bool on_idle(fw89_screen *s) {
	return fw89_screen_data(s) == &idle_def;
}

/* The menu's rows leave out *, which is always Other. */
static unsigned place_of(fw89_screen *s, unsigned row) {
	if (on_idle(s))
		return FW89_PLACE_SOFT_LEFT + row;
	return row < FW89_MENU_OTHER ? row : row + 1;
}

static const char *softkey_name(unsigned place) {
	return fw89_tr(place == FW89_PLACE_SOFT_LEFT ? "shortcuts.left" : "shortcuts.right");
}

static const char *const keys[FW89_MENU_PLACES] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#"};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static struct fw89_target t;
	static struct fw89_target_look look;
	unsigned place = place_of(s, i);
	const char *name = fw89_tr("mainmenu.empty");
	bool any = fw89_menu_get(place, &t);
	if (any) {
		fw89_target_look(&t, &look);
		name = look.name;
		r->icon = look.icon;
		r->app_id = look.app;
	}
	r->dimmed = !any || look.missing;
	if (softkey(place)) {
		r->label = softkey_name(place);
		r->second_line = name;
		r->second_line_scrolls = any && look.data;
	} else {
		r->number = keys[place];
		r->label = name;
		r->label_scrolls = any && look.data;
	}
}

static void build(fw89_screen *s) {
	bool idle = on_idle(s);
	fw89_screen_set_title(s, fw89_tr(idle ? "ui.idle_screen" : "mainmenu.name"));
	fw89_screen_set_list(s, idle ? FW89_PLACES - FW89_PLACE_SOFT_LEFT : FW89_MENU_PLACES - 1,
	        idle ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE, row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const char *failed(unsigned place) {
	return fw89_tr(softkey(place) ? "tools.failed" : "mainmenu.failed");
}

static const char *store(const struct fw89_target *t, void *ctx) {
	(void)ctx;
	return fw89_menu_set(selected, t) ? failed(selected) : NULL;
}

static void change(fw89_app *app) {
	char title[64];
	if (softkey(selected))
		snprintf(title, sizeof(title), "%s", softkey_name(selected));
	else
		snprintf(title, sizeof(title), "%s %s", fw89_tr("speeddial.key"), keys[selected]);
	struct target_pick p = {.title = title, .done = store};
	target_pick(app, &p);
}

static void activate(fw89_screen *s, unsigned i) {
	selected = place_of(s, i);
	change(fw89_screen_app(s));
}

static void changed(fw89_screen *s, int err) {
	if (err)
		fw89_error_show(failed(selected));
	fw89_screen_rebuild(s);
}

static void reset(fw89_screen *s, bool yes) {
	if (yes)
		changed(s, on_idle(s) ? fw89_softkeys_reset() : fw89_menu_reset());
}

enum { CHANGE, REMOVE, RESET };

static void choose(fw89_screen *s, int index) {
	static struct fw89_target t;
	if (index < 0)
		return;
	if (index == REMOVE && !fw89_menu_get(selected, &t))
		index = RESET;
	if (index == CHANGE) {
		change(fw89_screen_app(s));
	} else if (index == REMOVE) {
		changed(s, fw89_menu_set(selected, NULL));
	} else {
		bool idle = on_idle(s);
		struct fw89_dialog d = {.icon = idle ? FW89_ICON_KEYBOARD : FW89_ICON_SQUARES_FOUR,
		        .title = fw89_tr(idle ? "shortcuts.reset_ask" : "mainmenu.reset_ask"),
		        .text = fw89_tr(idle ? "shortcuts.reset_text" : "mainmenu.reset_text"),
		        .accept_label = fw89_tr("mainmenu.reset_ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = reset};
		fw89_dialog_show(s, &d);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	static struct fw89_target t;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	const char *items[3];
	unsigned n = 0;
	selected = place_of(s, fw89_list_focused_row(s));
	bool any = fw89_menu_get(selected, &t);
	items[n++] = fw89_tr(any ? "mainmenu.change" : "mainmenu.assign");
	if (any)
		items[n++] = fw89_tr("mainmenu.remove");
	items[n++] = fw89_tr(on_idle(s) ? "shortcuts.reset" : "mainmenu.reset");
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, choose);
	return true;
}

static const struct fw89_screen_definition idle_def = {
        .id = "idle", .build = build, .key = key, .row_chosen = activate};
static const struct fw89_screen_definition menu_def = {
        .id = "layout", .build = build, .key = key, .row_chosen = activate};

/* --- The list --------------------------------------------------------------------------------- */

enum { SPEED, IDLE, MENU };

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const struct {
		const char *label, *app;
		uint16_t icon;
	} rows[] = {
	        [SPEED] = {"speeddial.name", "speeddial", FW89_ICON_DEVICE_MOBILE},
	        [IDLE] = {"ui.idle_screen", NULL, FW89_ICON_CLOCK},
	        [MENU] = {"mainmenu.name", NULL, FW89_ICON_LIST},
	};
	(void)s;
	i += SPEED_DIAL ? 0 : IDLE;
	r->icon = rows[i].icon;
	r->app_id = rows[i].app; /* an icon pack's picture */
	r->label = fw89_tr(rows[i].label);
}

static void list_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("shortcuts.name"));
	fw89_screen_set_list(s, SPEED_DIAL ? 3 : 2, FW89_ROW_SINGLE, list_row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void open_row(fw89_app *app, unsigned i) {
#if SPEED_DIAL
	if (i == SPEED) {
		speed_push(app);
		return;
	}
#endif
	const struct fw89_screen_definition *def = i == IDLE ? &idle_def : &menu_def;
	fw89_screen_push(app, def, (void *)def);
}

static void list_activate(fw89_screen *s, unsigned i) {
	open_row(fw89_screen_app(s), i + (SPEED_DIAL ? 0 : IDLE));
}

static const struct fw89_screen_definition list_def = {
        .id = "shortcuts", .build = list_build, .row_chosen = list_activate};

/* --- The app ---------------------------------------------------------------------------------- */

static int create(fw89_app *app) {
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	(void)app;
#if SPEED_DIAL
	speed_free();
#endif
}

/* The grid owns folder names. Its stable folder number follows a moved tile. */
#define FOLDER_SIZE 12
struct folder {
	char path[128], title[FW89_TARGET_NAME_MAX];
	struct fw89_target items[FOLDER_SIZE];
	unsigned count;
};
static void folder_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct folder *f = fw89_screen_data(s);
	if (i == f->count) {
		r->label = fw89_tr("extras.add");
		r->icon = FW89_ICON_FOLDER_SIMPLE_PLUS;
		return;
	}
	static struct fw89_target_look look;
	fw89_target_look(&f->items[i], &look);
	r->label = look.name;
	r->icon = look.icon;
	r->app_id = look.app;
	r->label_scrolls = true;
}
static void folder_build(fw89_screen *s) {
	struct folder *f = fw89_screen_data(s);
	fw89_screen_set_title(s, f->title);
	fw89_screen_set_list(s, f->count + (f->count < FOLDER_SIZE), FW89_ROW_SINGLE, folder_row, 0);
	fw89_screen_set_softkeys(
	        s, f->count ? fw89_tr("extras.remove") : NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static int folder_save(struct folder *f) {
	return fw89_file_replace(f->path, f->items, f->count * sizeof(*f->items));
}
static const char *folder_add(const struct fw89_target *t, void *ctx) {
	struct folder *f = ctx;
	if (f->count >= FOLDER_SIZE)
		return fw89_tr("extras.full");
	for (unsigned i = 0; i < f->count; i++)
		if (!strcmp(f->items[i].id, t->id))
			return fw89_tr("extras.full");
	f->items[f->count++] = *t;
	if (folder_save(f)) {
		f->count--;
		return fw89_tr("mainmenu.failed");
	}
	return NULL;
}
static void folder_activate(fw89_screen *s, unsigned i) {
	struct folder *f = fw89_screen_data(s);
	if (i < f->count)
		fw89_target_open(&f->items[i]);
	else {
		struct target_pick pick = {.title = fw89_tr("extras.add"), .ctx = f, .done = folder_add};
		target_pick(fw89_screen_app(s), &pick);
	}
}
static bool folder_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS)
		return false;
	struct folder *f = fw89_screen_data(s);
	int index = fw89_menu_key_index(k);
	if (index >= 0) {
		if ((unsigned)index < f->count) {
			fw89_list_set_focused_row(s, (unsigned)index);
			folder_activate(s, (unsigned)index);
		}
		return true;
	}
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	unsigned i = fw89_list_focused_row(s);
	if (i >= f->count)
		return true;
	struct fw89_target old = f->items[i];
	f->count--;
	memmove(f->items + i, f->items + i + 1, (f->count - i) * sizeof(old));
	if (folder_save(f)) {
		memmove(f->items + i + 1, f->items + i, (f->count - i) * sizeof(old));
		f->items[i] = old;
		f->count++;
		fw89_error_show(fw89_tr("mainmenu.failed"));
	}
	fw89_screen_rebuild(s);
	return true;
}
static void release(fw89_screen *s) {
	free(fw89_screen_data(s));
}
static const struct fw89_screen_definition folder_def = {.id = "folder-menu",
        .build = folder_build,
        .row_chosen = folder_activate,
        .key = folder_key,
        .destroy = release};
static int folder_path(char *path, unsigned id) {
	char file[24];
	snprintf(file, sizeof(file), "folder%u", id);
	return fw89_app_get_file_path("mainmenu", file, path, 128);
}
static bool folder_name(fw89_screen *s, const char *value, const char **why, void *context) {
	(void)context;
	unsigned place = (uintptr_t)fw89_screen_data(s);
	bool used[FW89_MENU_PLACES] = {0};
	struct fw89_target t;
	*why = fw89_tr("mainmenu.failed");
	if (!*value || strlen(value) >= sizeof(t.name))
		return false;
	for (unsigned i = 0; i < FW89_MENU_PLACES; i++) {
		unsigned id;
		if (fw89_menu_get(i, &t) && sscanf(t.id, "folder:%u", &id) == 1 && id < FW89_MENU_PLACES)
			used[id] = true;
	}
	unsigned id = 0;
	while (id < FW89_MENU_PLACES && used[id])
		id++;
	char path[128];
	if (id == FW89_MENU_PLACES || folder_path(path, id) || fw89_file_replace(path, "", 0))
		return false;
	snprintf(t.id, sizeof(t.id), "folder:%u", id);
	strcpy(t.name, value);
	return !fw89_menu_set(place, &t);
}
static void open_folder(fw89_app *app, const char *id) {
	struct fw89_target t;
	unsigned n;
	if (sscanf(id, "folder:%u", &n) != 1 || n >= FW89_MENU_PLACES)
		return;
	for (unsigned i = 0; i < FW89_MENU_PLACES; i++) {
		if (!fw89_menu_get(i, &t) || strcmp(t.id, id))
			continue;
		struct folder *f = calloc(1, sizeof(*f));
		if (!f)
			break;
		strcpy(f->title, t.name);
		if (!folder_path(f->path, n)) {
			FILE *in = fopen(f->path, "rb");
			if (in) {
				size_t bytes = fread(f->items, 1, sizeof(f->items), in);
				bool ok = bytes % sizeof(*f->items) == 0 && fgetc(in) == EOF && !ferror(in);
				fclose(in);
				f->count = bytes / sizeof(*f->items);
				for (unsigned j = 0; j < f->count; j++) {
					struct fw89_target *e = f->items + j;
					if (!memchr(e->id, 0, sizeof(e->id)) || !memchr(e->name, 0, sizeof(e->name)) ||
					        !strncmp(e->id, "folder:", 7))
						ok = false;
				}
				if (ok && fw89_screen_push(app, &folder_def, f))
					return;
			}
		}
		free(f);
		break;
	}
	fw89_error_show(fw89_tr("mainmenu.failed"));
}
/* "idle", "menu" and "speed" are the pages; "change:PLACE" and "speed:DIGIT" open the picker. */
static void open_page(fw89_app *app, const char *arg) {
	if (!strcmp(arg, "search")) {
		target_search(app);
	} else if (!strncmp(arg, "folder:", 7))
		open_folder(app, arg);
	else if (!strncmp(arg, "newfolder:", 10)) {
		unsigned i = strtoul(arg + 10, NULL, 10);
		if (i < FW89_MENU_PLACES && i != FW89_MENU_OTHER) {
			struct fw89_editor_definition ed = {
			        .title = fw89_tr("extras.folder"), .text = "", .max_characters = 24, .done = folder_name};
			fw89_editor_push(app, &ed, (void *)(uintptr_t)i);
		}
	} else if (!strcmp(arg, "idle")) {
		open_row(app, IDLE);
	} else if (!strcmp(arg, "menu")) {
		open_row(app, MENU);
	} else if (!strncmp(arg, "change:", 7)) {
		unsigned place = (unsigned)strtoul(arg + 7, NULL, 10);
		if (place < FW89_PLACES && place != FW89_MENU_OTHER) {
			selected = place;
			change(app);
		}
#if SPEED_DIAL
	} else if (!strcmp(arg, "speed")) {
		open_row(app, SPEED);
	} else if (!strncmp(arg, "speed:", 6) && arg[6] >= '1' && arg[6] <= '9' && !arg[7]) {
		speed_pick(app, arg[6]);
#endif
	}
}

const struct fw89_app_definition fw89_app_shortcuts = {.id = "shortcuts",
        .name = "shortcuts.name",
        .icon = FW89_ICON_KEYBOARD,
        .hidden_in_menu = true,
        .create = create,
        .open = open_page,
        .destroy = destroy};
