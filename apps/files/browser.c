/* SPDX-License-Identifier: MIT */
/* Folder commands. Menus and the keypad use the same actions. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "files.h"

#define VERSION   3
#define FAVORITES 12
#define COUNT(a)  (sizeof(a) / sizeof((a)[0]))

enum command {
	MARK,
	INVERT,
	SWITCH,
	PROPERTIES,
	DRIVE,
	UP,
	FIRST,
	RENAME,
	FILTER,
	COPY,
	MOVE,
	COPY_TO,
	MOVE_TO,
	PASTE,
	NEW_DIR,
	NEW_FILE,
	DELETE,
	DOWN,
	ROOT,
	FAVORITES_LIST,
	ADD_FAVORITE,
	ADD_FOLDER,
	PATH,
	COPY_PATH,
	REFRESH,
	PREV,
	NEXT,
	VIEW,
	SORT,
	CLIPBOARD,
	NAVIGATION,
	SETTINGS,
	HELP,
	FULL,
	ZIP_CLIP,
	CREATE_ZIP,
	COUNT_COMMANDS
};
static const uint8_t defaults[2][12] = {{MARK, SWITCH, PROPERTIES, UP, RENAME, COPY, MOVE, NEW_DIR,
                                                DELETE, DOWN, INVERT, FAVORITES_LIST},
        {VIEW, NAVIGATION, DRIVE, FIRST, FILTER, COPY_TO, MOVE_TO, NEW_FILE, COUNT_COMMANDS, ROOT,
                HELP, ADD_FAVORITE}};
/* Avoid writing unchanged preferences on every visit to Files. */
static uint32_t stamp(const struct files_prefs *p) {
	const uint8_t *bytes = (const uint8_t *)p;
	uint32_t value = 2166136261u;
	for (unsigned i = 0; i < sizeof(*p); i++)
		value = (value ^ bytes[i]) * 16777619u;
	return value;
}
static bool valid_path(const char *path) {
	if (!memchr(path, 0, FOP_PATH_MAX) || (*path && files_drive_of(path) == DRIVE_NONE))
		return false;
	for (const char *p = strchr(path, '/'); p; p = strchr(p + 1, '/'))
		if (p[1] == '/' || (!strncmp(p, "/..", 3) && (!p[3] || p[3] == '/')))
			return false;
	return true;
}
/* A bad entry is cleared, and the rest of the settings is kept. */
static void check_entries(struct files_prefs *p) {
	for (struct panel *v = p->panels; v < p->panels + COUNT(p->panels); v++) {
		if (!p->restore || !valid_path(v->path) || !memchr(v->name, 0, sizeof(v->name)))
			v->path[0] = v->name[0] = 0;
		if (!memchr(v->mask, 0, sizeof(v->mask)))
			v->mask[0] = 0;
		if (v->view > GALLERY)
			v->view = COMPACT;
		if (v->sort > MODIFIED)
			v->sort = NAME;
		v->reverse = v->reverse == 1;
	}
	unsigned n = 0;
	for (unsigned i = 0; i < FAVORITES; i++) {
		const struct favorite *v = p->favorites + i;
		if (v->path[0] && valid_path(v->path) && memchr(v->name, 0, sizeof(v->name))) {
			if (n != i)
				p->favorites[n] = *v;
			n++;
		}
	}
	memset(p->favorites + n, 0, (FAVORITES - n) * sizeof(*p->favorites));
}
static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct stat st;
	return !stat(path, &st) && st.st_size == (off_t)sizeof(struct files_prefs);
}
void files_prefs_load(struct files *f) {
	struct files_prefs *p = &f->prefs;
	char path[128];
	if (!fw89_app_path_to_read_of(FW89_BUILTIN_APP, "prefs", path, sizeof(path))) {
		int fd = fw89_file_open_legacy(path, complete, NULL);
		if (fd >= 0) {
			bool ok = read(fd, p, sizeof(*p)) == sizeof(*p) &&
			          (p->version == VERSION || p->version == 2) && p->active < 2;
			close(fd);
			if (ok) {
				check_entries(p);
				for (unsigned j = 0; j < 2; j++)
					for (unsigned i = 0; i < 12; i++)
						if (p->version == 2 && p->bindings[j][i] == CREATE_ZIP)
							p->bindings[j][i] = COUNT_COMMANDS;
						else if (p->bindings[j][i] > COUNT_COMMANDS)
							p->bindings[j][i] = defaults[j][i];
				f->prefs_stamp = stamp(p);
				p->version = VERSION;
				p->reserved = 0;
				/* Older settings could hide the cache drive. */
				p->drives &= (1u << DRIVE_CONFIG) | (1u << DRIVE_CARD);
				return;
			}
		}
	}
	memset(p, 0, sizeof(*p));
	p->version = VERSION;
	p->panels[0].view = p->panels[1].view = COMPACT;
	memcpy(p->bindings, defaults, sizeof(defaults));
	f->prefs_stamp = stamp(p);
}
void files_prefs_save(struct files *f) {
	char path[128];
	struct files_prefs *p = malloc(sizeof(*p));
	if (!p)
		return;
	*p = f->prefs;
	if (!p->restore)
		for (unsigned i = 0; i < 2; i++) {
			memset(p->panels[i].path, 0, sizeof(p->panels[i].path));
			memset(p->panels[i].name, 0, sizeof(p->panels[i].name));
		}
	uint32_t now = stamp(p);
	if (now != f->prefs_stamp && p->version == VERSION &&
	        !fw89_app_get_path("prefs", path, sizeof(path)) &&
	        !fw89_file_replace(path, p, sizeof(*p)))
		f->prefs_stamp = now;
	free(p);
}

static const char *next_char(const char *s) {
	if (*s)
		while (((unsigned char)*++s & 192) == 128) {
		}
	return s;
}
static bool same_char(const char *a, const char *b) {
	char x[8], y[8];
	snprintf(x, sizeof(x), "%.*s", (int)(next_char(a) - a), a);
	snprintf(y, sizeof(y), "%.*s", (int)(next_char(b) - b), b);
	return fw89_name_equals(x, y);
}
/* Wildcards match a whole UTF-8 character. Only the last star needs backtracking. */
bool files_match(const char *pattern, const char *name) {
	const char *star = NULL, *last = NULL;
	while (*name) {
		if (*pattern == '*') {
			star = ++pattern;
			last = name;
		} else if (*pattern == '?') {
			pattern++;
			name = next_char(name);
		} else if (*pattern && same_char(pattern, name)) {
			pattern = next_char(pattern);
			name = next_char(name);
		} else if (star && *last) {
			pattern = star;
			name = last = next_char(last);
		} else
			return false;
	}
	while (*pattern == '*')
		pattern++;
	return !*pattern;
}

static const char *const labels[] = {"files.mark_next", "files.invert", "files.switch_panel",
        "files.info", "files.drive_info", "files.page_up", "files.first", "files.rename",
        "files.filter", "files.clip_copy", "files.clip_move", "files.copy_panel",
        "files.move_panel", "files.paste", "files.new_folder", "files.new_file", "files.delete",
        "files.page_down", "files.root", "files.favorites", "files.favorite_add",
        "files.favorite_here", "files.path", "files.copy_path", "files.refresh", "files.prev_drive",
        "files.next_drive", "files.view", "files.sort", "files.clipboard", "files.navigate",
        "files.preferences", "files.keys", "files.full", "files.zip_queue", "documents.zip"};
static const char *tr(int c) {
	return fw89_tr(labels[c]);
}
static const char *plain(unsigned c) {
	switch (c) {
		case MARK:
			return fw89_tr("files.mark_plain");
		case INVERT:
			return fw89_tr("files.invert_plain");
		case SWITCH:
			return fw89_tr("files.switch_plain");
		case FAVORITES_LIST:
			return fw89_tr("files.favorites_plain");
		case COUNT_COMMANDS:
			return fw89_tr("files.unbound");
		default:
			return tr(c);
	}
}
/* Keep a form's changes separate from the live browser until Save succeeds. */
struct files_form {
	char path[FOP_PATH_MAX]; /* of the folder it was opened in */
	unsigned panel;
	unsigned mode;
	unsigned binding, hold; /* the key that gets another action */
	uint8_t restore, full, drives, hidden, keep_lit, bindings[2][12];
	uint8_t sort, reverse;
	char mask[64];
};

/* Several forms can be open, each above its folder. Its key pages and filter editor share it. */
static struct files_form *editing(fw89_screen *s) {
	return fw89_screen_data(s);
}
static struct files_folder *form_folder(fw89_screen *s) {
	struct files_folder *d = files_of(s)->folders;
	return d && !strcmp(d->path, editing(s)->path) ? d : NULL;
}
static void discard(fw89_screen *s) {
	free(editing(s));
}
static void apply_form(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct files *f = files_of(s);
	struct files_form *a = editing(s);
	struct files_folder *d = form_folder(s);
	struct files_prefs *next = malloc(sizeof(*next));
	if (!next) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	*next = f->prefs;
	struct panel *panel = next->panels + a->panel;
	bool clear = false;
	if (a->mode == SORT) {
		clear = strcmp(panel->mask, a->mask) != 0;
		panel->sort = a->sort;
		panel->reverse = a->reverse;
		strcpy(panel->mask, a->mask);
	} else {
		next->restore = a->restore;
		next->full = a->full;
		next->drives = a->drives;
		clear = next->hidden != a->hidden;
		next->hidden = a->hidden;
		next->keep_lit = a->keep_lit;
		memcpy(next->bindings, a->bindings, sizeof(next->bindings));
	}
	char path[128];
	int err = fw89_app_get_path("prefs", path, sizeof(path));
	if (!err)
		err = fw89_file_replace(path, next, sizeof(*next));
	if (err) {
		free(next);
		files_error(s, "files.preferences", err, DRIVE_PHONE);
		return;
	}
	f->prefs = *next;
	free(next);
	f->prefs_stamp = stamp(&f->prefs);
	if (d && clear && d->selecting)
		files_select_end(d->screen);
	if (d && (a->mode == SORT || clear))
		d->stale = true;
	if (clear && f->other)
		f->other->stale = true;
	fw89_screen_pop(s);
}
static bool form_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->role != FW89_KEY_ROLE_SOFT_LEFT || k->type != FW89_KEY_PRESS)
		return false;
	struct files_form *a = editing(s);
	struct files_folder *d = form_folder(s);
	if (d && d->marked && (a->mode == SORT ? strcmp(a->mask, d->panel->mask) != 0
	                                  : a->hidden != files_of(s)->prefs.hidden)) {
		struct fw89_dialog dialog = {.icon = FW89_ICON_WARNING,
		        .title = tr(a->mode),
		        .text = fw89_tr("files.clear_marks"),
		        .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = apply_form};
		fw89_dialog_show(s, &dialog);
	} else
		apply_form(s, true);
	return true;
}
static const char *const digits[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "#"};
/* The sheet copies its labels. Keep key assignments independent of translations.
 * A leading ~ marks a hold in the key legend. */
static const char *key_hint(
        const struct files_prefs *prefs, const uint8_t (*map)[12], unsigned c, char *text) {
	char *at = text;
	for (unsigned how = 0; how < 2; how++) {
		for (unsigned k = 0; k < 12; k++) {
			if (map[how][k] != c)
				continue;
			*at++ = '\t';
			if (how)
				*at++ = '~';
			*at++ = *digits[k];
		}
	}
	if (c == PASTE) {
		memcpy(at, "\tSend", 5);
		at += 5;
	}
	if ((c == PREV || c == NEXT) && prefs->panels[prefs->active].view != GALLERY) {
		*at++ = '\t';
		*at++ = c == PREV ? '<' : '>';
	}
	*at = 0;
	return at == text ? NULL : text;
}
void files_menu(fw89_screen *s, const char *title, const char *const *keys, unsigned n,
        void (*done)(fw89_screen *, int)) {
	const struct files_prefs *prefs = &files_of(s)->prefs;
	const char *items[32] = {0};
	char *owned[32] = {0};
	if (n > COUNT(items))
		return;
	for (unsigned i = 0; i < n; i++) {
		items[i] = fw89_tr(keys[i]);
		char hint[80] = "";
		if ((!strcmp(keys[i], "files.open") || !strcmp(keys[i], "files.play")) &&
		        !((struct files_folder *)fw89_screen_data(s))->selecting)
			strcpy(hint, "\tOK");
		else
			for (unsigned c = 0; c < COUNT_COMMANDS; c++) {
				if (strcmp(labels[c], keys[i]))
					continue;
				items[i] = plain(c);
				key_hint(prefs, prefs->bindings, c, hint);
				break;
			}
		if (!hint[0])
			continue;
		size_t len = strlen(items[i]) + strlen(hint) + 1;
		owned[i] = malloc(len);
		if (owned[i]) {
			snprintf(owned[i], len, "%s%s", items[i], hint);
			items[i] = owned[i];
		}
	}
	fw89_sheet(s, title, items, n, 0, done);
	for (unsigned i = 0; i < n; i++)
		free(owned[i]);
}

static void key_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct files_form *p = editing(s);
	if (i == COUNT(digits)) {
		r->label = fw89_tr("keys.reset");
		return;
	}
	r->kind = FW89_ROW_KEY;
	r->label = digits[i];
	r->second_line = plain(p->bindings[0][i]);
	r->value = plain(p->bindings[1][i]);
}
static void keys_build(fw89_screen *s) {
	fw89_screen_set_title(s, tr(HELP));
	fw89_screen_set_list(s, COUNT(digits) + 1, FW89_ROW_MIXED, key_row, 0);
	if (editing(s)->mode == HELP)
		fw89_screen_set_softkeys(s, fw89_tr("files.save"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
	else
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static void assign(fw89_screen *s, unsigned cmd) {
	struct files_form *a = editing(s);
	a->bindings[a->hold][a->binding] = cmd;
	fw89_screen_rebuild(s);
}
static void action_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char hint[80];
	r->label = plain(i);
	if (i < COUNT_COMMANDS)
		r->number = key_hint(&files_of(s)->prefs, editing(s)->bindings, i, hint);
}
static void actions_build(fw89_screen *s) {
	struct files_form *a = editing(s);
	fw89_screen_set_title(s, fw89_tr(a->hold ? "keys.hold" : "keys.press"));
	fw89_screen_set_list(s, COUNT_COMMANDS + 1, FW89_ROW_SINGLE, action_row,
	        a->bindings[a->hold][a->binding]);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static void action_chosen(fw89_screen *s, unsigned i) {
	assign(s, i);
	fw89_screen_pop(s);
}
static const struct fw89_screen_definition actions_def = {
        .id = "binding", .build = actions_build, .row_chosen = action_chosen};
static void press_chosen(fw89_screen *s, int i) {
	if (i < 0)
		return;
	editing(s)->hold = i;
	fw89_screen_push(fw89_screen_app(s), &actions_def, editing(s));
}
static void reset_keys(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	memcpy(editing(s)->bindings, defaults, sizeof(defaults));
	fw89_screen_rebuild(s);
}
static void key_chosen(fw89_screen *s, unsigned i) {
	if (i == COUNT(digits)) {
		struct fw89_dialog dlg = {.icon = FW89_ICON_KEYBOARD,
		        .title = fw89_tr("keys.reset_ask"),
		        .text = fw89_tr("keys.reset_text"),
		        .accept_label = fw89_tr("ui.ok"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = reset_keys};
		fw89_dialog_show(s, &dlg);
		return;
	}
	editing(s)->binding = i;
	const char *items[] = {fw89_tr("keys.press"), fw89_tr("keys.hold")};
	fw89_sheet(s, digits[i], items, 2, 0, press_chosen);
}
static bool keys_key(fw89_screen *s, const struct fw89_key *k) {
	return editing(s)->mode == HELP && form_key(s, k);
}
/* From the settings they are a page of that form. */
static void keys_destroy(fw89_screen *s) {
	if (editing(s)->mode == HELP)
		discard(s);
}
static const struct fw89_screen_definition keys_def = {.key = keys_key,
        .destroy = keys_destroy,
        .id = "shortcuts",
        .build = keys_build,
        .row_chosen = key_chosen};
static void run(fw89_screen *s, int c);
static void menu(fw89_screen *s, int title, const uint8_t *cmd, unsigned n,
        void (*done)(fw89_screen *, int)) {
	const char *items[24];
	for (unsigned i = 0; i < n; i++)
		items[i] = labels[cmd[i]];
	files_menu(s, tr(title), items, n, done);
}

static bool target(fw89_screen *s, char *path) {
	struct files_folder *d = fw89_screen_data(s);
	unsigned i = files_focus(s);
	if (i < d->n)
		return !fw89_path_join(d->path, d->e[i].name, path, FOP_PATH_MAX);
	strcpy(path, d->path);
	return true;
}
static void change_drive(fw89_screen *s, int step) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_data(s);
	int current = files_drive_of(d->path);
	char **location = f->location[f->prefs.active];
	if (current != DRIVE_NONE) {
		/* Store two short strings in one allocation and never retain a third directory listing. */
		unsigned at = files_focus(s);
		const char *name = at < d->n ? d->e[at].name : "";
		size_t len = strlen(d->path) + 1;
		char *record = malloc(len + strlen(name) + 1);
		if (record) {
			memcpy(record, d->path, len);
			strcpy(record + len, name);
			free(location[current]);
			location[current] = record;
		}
	}
	for (int i = 1; i <= DRIVE_COUNT; i++) {
		int drive = (current + step * i + DRIVE_COUNT) % DRIVE_COUNT;
		if ((f->prefs.drives & (1u << drive)) || !files_drive_ready(drive))
			continue;
		struct stat st;
		const char *saved = location[drive];
		if (saved && (!strcmp(saved, FILES_PACKAGES) || (!stat(saved, &st) && S_ISDIR(st.st_mode))))
			files_navigate(s, saved, saved + strlen(saved) + 1);
		else
			files_navigate(s, drive == DRIVE_APPS ? FILES_PACKAGES : files_drive_root(drive), NULL);
		return;
	}
}
static void view_chosen(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct files_folder *d = fw89_screen_data(s);
	d->panel->view = i;
	if (i != GALLERY)
		files_grid_cancel(d);
	fw89_screen_rebuild(s);
}
enum setting {
	RESTORE,
	SCREEN,
	CONFIG,
	CARD,
	HIDDEN,
	SYSTEM,
	BOTH,
	LIGHT,
	KEYS,
	NSETTINGS
};
static const char *const setting_names[] = {"files.restore_folders", "files.full_screen",
        "files.drive_config", "files.drive_card", "files.hidden_files", "files.system_files",
        "files.show_all", "files.light", "files.keys"};
static const char *const setting_hints[] = {"files.restore_hint", "files.screen_hint",
        "files.config_hint", "files.card_hint", "files.hidden_hint", "files.system_hint",
        "files.both_hint", "files.light_hint", "files.keys_hint"};
static const char *const fields[] = {
        "files.name_label", "files.extension", "files.size", "files.modified"};
static const char *const directions[] = {"files.ascending", "files.descending"};
static bool has_setting(unsigned i) {
	return i == CONFIG ? files_drive_ready(DRIVE_CONFIG) : i != CARD || fw89_device_has_card_slot();
}
static unsigned settings_count(void) {
	unsigned n = 0;
	for (unsigned i = 0; i < NSETTINGS; i++)
		n += has_setting(i);
	return n;
}
static unsigned setting(unsigned row) {
	unsigned i = 0;
	while (!has_setting(i) || row--)
		i++;
	return i;
}
static void form_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct files_form *a = editing(s);
	const struct files_prefs *prefs = &files_of(s)->prefs;
	r->label_scrolls = true;
	r->second_line_scrolls = true;
	static char hint[128];
	if (a->mode == SORT) {
		r->tail = FW89_ROW_TAIL_ARROW;
		if (i < 2) {
			r->label = fw89_tr(i ? "files.direction" : "files.sort_field");
			r->second_line = fw89_tr(i ? directions[a->reverse] : fields[a->sort]);
		} else if (i == 2) {
			r->label = tr(FILTER);
			r->second_line = a->mask[0] ? a->mask : fw89_tr("files.filter_hint");
			r->number = key_hint(prefs, a->bindings, FILTER, hint);
		} else {
			r->tail = FW89_ROW_TAIL_NONE;
			r->label = fw89_tr("files.clear_filter");
			r->second_line = fw89_tr("files.all_names");
		}
		return;
	}
	i = setting(i);
	r->label = fw89_tr(setting_names[i]);
	r->second_line = fw89_tr(setting_hints[i]);
	r->tail = FW89_ROW_TAIL_TOGGLE;
	switch (i) {
		case RESTORE:
			r->on = a->restore;
			break;
		case SCREEN:
			r->on = a->full;
			r->number = key_hint(prefs, a->bindings, FULL, hint);
			break;
		case CONFIG:
		case CARD:
			r->on = !(a->drives & (1u << (i == CONFIG ? DRIVE_CONFIG : DRIVE_CARD)));
			break;
		case HIDDEN:
			r->on = !(a->hidden & 2);
			break;
		case SYSTEM:
			r->on = !(a->hidden & 4);
			break;
		case BOTH:
			r->on = !a->hidden;
			break;
		case LIGHT:
			r->on = a->keep_lit;
			break;
		case KEYS:
			r->tail = FW89_ROW_TAIL_ARROW;
			r->number = key_hint(prefs, a->bindings, HELP, hint);
			break;
	}
}
static void form_build(fw89_screen *s) {
	struct files_form *a = editing(s);
	fw89_screen_set_title(s, tr(a->mode));
	unsigned n = a->mode == SORT ? 3 + !!a->mask[0] : settings_count();
	fw89_screen_set_list(s, n, FW89_ROW_DOUBLE, form_row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("files.save"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}
static void field_chosen(fw89_screen *s, int i) {
	if (i >= 0) {
		editing(s)->sort = i;
		fw89_list_refresh_visible_rows(s);
	}
}
static void direction_chosen(fw89_screen *s, int i) {
	if (i >= 0) {
		editing(s)->reverse = i;
		fw89_list_refresh_visible_rows(s);
	}
}
static bool mask_done(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)s;
	struct files_form *a = context;
	if (strlen(text) >= sizeof(a->mask)) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	strcpy(a->mask, text);
	return true;
}
static void form_activate(fw89_screen *s, unsigned i) {
	struct files_form *a = editing(s);
	if (a->mode == SORT) {
		if (i < 2) {
			const char *items[4];
			unsigned n = i ? COUNT(directions) : COUNT(fields);
			for (unsigned j = 0; j < n; j++)
				items[j] = fw89_tr(i ? directions[j] : fields[j]);
			fw89_sheet(s, fw89_tr(i ? "files.direction" : "files.sort_field"), items, n,
			        i ? a->reverse : a->sort, i ? direction_chosen : field_chosen);
		} else if (i == 2) {
			struct fw89_editor_definition def = {
			        .title = tr(FILTER), .text = a->mask, .max_characters = 63, .done = mask_done};
			fw89_editor_push(files_of(s)->app, &def, a);
		} else {
			a->mask[0] = 0;
			fw89_list_set_focused_row(s, 2);
			fw89_screen_rebuild(s);
		}
		return;
	}
	i = setting(i);
	switch (i) {
		case RESTORE:
			a->restore ^= 1;
			break;
		case SCREEN:
			a->full ^= 1;
			break;
		case CONFIG:
		case CARD:
			a->drives ^= 1u << (i == CONFIG ? DRIVE_CONFIG : DRIVE_CARD);
			break;
		case HIDDEN:
			a->hidden ^= 2;
			break;
		case SYSTEM:
			a->hidden ^= 4;
			break;
		case BOTH:
			a->hidden = a->hidden ? 0 : 6;
			break;
		case LIGHT:
			a->keep_lit ^= 1;
			break;
		case KEYS:
			fw89_screen_push(files_of(s)->app, &keys_def, a);
			return;
	}
	fw89_list_refresh_visible_rows(s);
}
static const struct fw89_screen_definition settings_def = {.id = "settings",
        .build = form_build,
        .key = form_key,
        .row_chosen = form_activate,
        .destroy = discard};
static const struct fw89_screen_definition sort_def = {.id = "sort",
        .build = form_build,
        .key = form_key,
        .row_chosen = form_activate,
        .destroy = discard};
static void edit_preferences(fw89_screen *s, int c) {
	struct files *f = files_of(s);
	struct files_form *a = calloc(1, sizeof(*a));
	if (!a) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	struct files_folder *d = fw89_screen_data(s);
	strcpy(a->path, d->path);
	a->panel = f->prefs.active;
	a->mode = c == FILTER ? SORT : c;
	a->sort = d->panel->sort;
	a->reverse = d->panel->reverse;
	strcpy(a->mask, d->panel->mask);
	a->restore = f->prefs.restore;
	a->full = f->prefs.full;
	a->drives = f->prefs.drives;
	a->hidden = f->prefs.hidden;
	a->keep_lit = f->prefs.keep_lit;
	memcpy(a->bindings, f->prefs.bindings, sizeof(a->bindings));
	fw89_screen *form = fw89_screen_push(f->app,
	        c == HELP         ? &keys_def
	        : a->mode == SORT ? &sort_def
	                          : &settings_def,
	        a);
	if (!form) {
		free(a);
		return;
	}
	if (c == FILTER) {
		fw89_list_set_focused_row(form, 2);
		form_activate(form, 2);
	}
}
/* The list can change while a sheet or an editor is open: in another folder above it. */
static struct favorite *favorite_of(struct files *f, const struct files_edit *ed) {
	for (struct favorite *v = f->prefs.favorites; ed && v < f->prefs.favorites + FAVORITES; v++)
		if (v->path[0] && !strcmp(v->path, ed->dir) && !strcmp(v->name, ed->old))
			return v;
	return NULL;
}
static bool favorite_edited(fw89_screen *s, const char *text, const char **why, void *context) {
	const struct files_edit *ed = context;
	struct favorite *v = favorite_of(files_of(s), ed);
	bool path = ed->file;
	if (!v) {
		*why = fw89_tr("files.err_gone");
		return false;
	}
	if (!*text || strlen(text) >= (path ? sizeof(v->path) : sizeof(v->name)) ||
	        (path && !valid_path(text))) {
		*why = fw89_tr("files.name_bad");
		return false;
	}
	strcpy(path ? v->path : v->name, text);
	return true;
}
static void favorite_action(fw89_screen *s, int i) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_data(s);
	struct favorite *v = favorite_of(f, d->edit);
	if (!v)
		return;
	unsigned n = v - f->prefs.favorites;
	if (i == 0) {
		struct stat st;
		if (stat(v->path, &st))
			files_error(s, labels[FAVORITES_LIST], -errno, files_drive_of(v->path));
		else if (S_ISDIR(st.st_mode))
			files_navigate(s, v->path, NULL);
		else
			files_open_file(s, v->path);
	} else if (i == 1 || i == 2) {
		struct fw89_editor_definition def = {.title = i == 1 ? tr(RENAME) : tr(PATH),
		        .text = i == 1 ? v->name : v->path,
		        .max_characters = i == 1 ? 79 : 255,
		        .done = favorite_edited};
		d->edit->file = i == 2;
		fw89_editor_push(f->app, &def, d->edit);
	} else if (i == 3 && n) {
		struct favorite swap = *v;
		*v = v[-1];
		v[-1] = swap;
		run(s, FAVORITES_LIST);
	} else if (i == 4) {
		memmove(v, v + 1, (FAVORITES - 1 - n) * sizeof(*v));
		memset(f->prefs.favorites + FAVORITES - 1, 0, sizeof(*v));
		run(s, FAVORITES_LIST);
	}
}
static void remove_selected(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct files *f = files_of(s);
	struct favorite *v = f->prefs.favorites;
	unsigned n = 0;
	while (n < FAVORITES && v[n].path[0])
		n++;
	if ((unsigned)i == n) {
		unsigned out = 0;
		for (unsigned j = 0; j < n; j++)
			if (!(f->remove_faves & (1u << j)))
				v[out++] = v[j];
		memset(v + out, 0, (FAVORITES - out) * sizeof(*v));
		run(s, FAVORITES_LIST);
		return;
	}
	if ((unsigned)i < n)
		f->remove_faves ^= 1u << i;
	const char *items[FAVORITES + 1];
	char labels[FAVORITES][88];
	for (unsigned j = 0; j < n; j++) {
		snprintf(labels[j], sizeof(labels[j]), "%s %s", f->remove_faves & (1u << j) ? "[x]" : "[ ]",
		        v[j].name);
		items[j] = labels[j];
	}
	items[n] = fw89_tr("ui.done");
	fw89_sheet(s, fw89_tr("files.remove_faves"), items, n + 1, (unsigned)i < n ? i : 0,
	        remove_selected);
}
static void favorite_choose(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct files *f = files_of(s);
	if (i == FAVORITES ||
	        (!f->prefs.favorites[i].path[0] && i > 0 && !f->prefs.favorites[i - 1].path[0])) {
		f->remove_faves = 0;
		remove_selected(s, 99);
		return;
	}
	if (!f->prefs.favorites[i].path[0]) {
		run(s, ADD_FOLDER);
		return;
	}
	struct files_edit *ed = files_edit_new(fw89_screen_data(s));
	if (!ed)
		return;
	strcpy(ed->dir, f->prefs.favorites[i].path);
	strcpy(ed->old, f->prefs.favorites[i].name);
	const char *items[] = {fw89_tr("files.open"), tr(RENAME), tr(PATH), fw89_tr("files.move_up"),
	        fw89_tr("files.remove_link")};
	fw89_sheet(s, f->prefs.favorites[i].name, items, COUNT(items), 0, favorite_action);
}
static void favorites(fw89_screen *s, int c) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_data(s);
	const char *items[FAVORITES + 2];
	unsigned n = 0;
	char path[FOP_PATH_MAX];
	if (c == ADD_FOLDER)
		strcpy(path, d->path);
	else if (!target(s, path))
		return;
	while (n < FAVORITES && f->prefs.favorites[n].path[0]) {
		struct favorite *v = f->prefs.favorites + n;
		if (c != FAVORITES_LIST && !strcmp(v->path, path)) {
			favorite_choose(s, n);
			return;
		}
		items[n++] = v->name;
	}
	if (c == FAVORITES_LIST) {
		char label[160], hint[80];
		if (n < FAVORITES) {
			key_hint(&f->prefs, f->prefs.bindings, ADD_FOLDER, hint);
			snprintf(label, sizeof(label), "%s%s", tr(ADD_FOLDER), hint);
			items[n++] = label;
		}
		if (n > 1)
			items[n++] = fw89_tr("files.remove_faves");
		fw89_sheet(s, plain(c), items, n, 0, favorite_choose);
	} else if (n == FAVORITES)
		fw89_error_show(fw89_tr("files.limit"));
	else {
		struct favorite *v = f->prefs.favorites + n;
		strcpy(v->path, path);
		const char *name = fw89_path_file_name(path);
		size_t len = strlen(name);
		if (len >= sizeof(v->name)) {
			len = sizeof(v->name) - 1;
			while (len && ((unsigned char)name[len] & 192) == 128)
				len--;
		}
		memcpy(v->name, name, len);
		v->name[len] = 0;
		fw89_toast_show(tr(FAVORITES_LIST), FW89_ICON_CHECK);
	}
}

static const uint8_t nav[] = {SWITCH, INVERT, CREATE_ZIP, FAVORITES_LIST, ADD_FAVORITE, ADD_FOLDER,
        UP, DOWN, FIRST, ROOT, PREV, NEXT, PATH, COPY_PATH, DRIVE, REFRESH};
static const uint8_t clip[] = {COPY, MOVE, PASTE, CLIPBOARD, COPY_TO, MOVE_TO, ZIP_CLIP};
static unsigned nav_items(fw89_screen *s, uint8_t *out) {
	struct files_folder *d = fw89_screen_data(s);
	unsigned n = 0;
	for (unsigned i = 0; i < COUNT(nav); i++) {
		if (!d->n && (nav[i] == INVERT || nav[i] == ADD_FAVORITE))
			continue;
		if (nav[i] == CREATE_ZIP &&
		        (!d->n || d->err || files_drive_readonly(files_drive_of(d->path))))
			continue;
		out[n++] = nav[i];
	}
	return n;
}
static void nav_chosen(fw89_screen *s, int i) {
	uint8_t items[COUNT(nav)];
	if ((unsigned)i < nav_items(s, items))
		run(s, items[i]);
}
static void clip_chosen(fw89_screen *s, int i) {
	if (i == 3)
		files_clipboard(s);
	else if (i >= 0)
		run(s, clip[i]);
}
static void run(fw89_screen *s, int c) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_data(s);
	unsigned at = files_focus(s);
	bool item = at < d->n;
	int drive = files_drive_of(d->path);
	bool writable = !d->err && files_drive_ready(drive) && !files_drive_readonly(drive);
	switch (c) {
		case MARK:
			if (item) {
				files_mark(s, at);
				if (at + 1 < d->n)
					files_go(s, at + 1);
			}
			break;
		case INVERT:
			if (!d->n)
				break;
			for (unsigned i = 0; i < d->n; i++)
				d->e[i].marked = !d->e[i].marked;
			d->marked = d->n - d->marked;
			d->selecting = true;
			fw89_screen_rebuild(s);
			break;
		case SWITCH:
			files_switch(s);
			break;
		case UP:
		case DOWN:
		case FIRST: {
			unsigned page = d->gallery ? 9
			                           : (fw89_theme_size(FW89_SIZE_SCREEN_H) < 200 ? 3 : 5) *
			                                     (d->panel->view == COMPACT ? 2 : 1);
			if (d->n)
				files_go(s, c == FIRST ? 0
				            : c == UP  ? (at > page ? at - page : 0)
				                       : (at + page < d->n ? at + page : d->n - 1));
			break;
		}
		case PREV:
		case NEXT:
			change_drive(s, c == NEXT ? 1 : -1);
			break;
		case ROOT:
			files_navigate(s, drive == DRIVE_APPS ? FILES_PACKAGES : files_drive_root(drive), NULL);
			break;
		case CREATE_ZIP:
			if (writable && item)
				files_create_zip(s);
			break;
		case HELP:
		case SORT:
		case SETTINGS:
		case FILTER:
			edit_preferences(s, c);
			break;
		case PATH:
		case COPY_PATH:
		case DRIVE: {
			char text[FOP_PATH_MAX];
			if (c == DRIVE) {
				uint64_t avail, total;
				if (!files_space(drive, &avail, &total, NULL) || !total || avail > total) {
					fw89_error_show(files_error_text(text, sizeof(text),
					        files_drive_readonly(drive) ? -EROFS : -EIO, drive));
					return;
				}
				char a[32], b[32], u[32];
				fw89_format_size(a, sizeof(a), avail);
				fw89_format_size(b, sizeof(b), total);
				fw89_format_size(u, sizeof(u), total - avail);
				snprintf(text, sizeof(text), "%s %s (%u%%)\n%s %s\n%s %s",
				        fw89_tr("files.free_space"), a, (unsigned)(avail * 100 / total),
				        fw89_tr("files.used_space"), u, fw89_tr("files.total_space"), b);
			} else if (c == COPY_PATH) {
				if (target(s, text) && !fw89_clipboard_set_text(text))
					fw89_toast_show(tr(c), FW89_ICON_CHECK);
				return;
			} else
				strcpy(text, d->path);
			struct fw89_dialog dialog = {.icon = FW89_ICON_INFO,
			        .title = c == DRIVE ? files_drive_name(drive) : tr(c),
			        .text = text,
			        .dismiss_label = fw89_tr("ui.ok")};
			fw89_dialog_show(s, &dialog);
			break;
		}
		case VIEW: {
			const char *items[] = {
			        fw89_tr("files.extended"), fw89_tr("files.compact"), fw89_tr("files.gallery")};
			fw89_sheet(s, tr(c), items, 3, d->panel->view, view_chosen);
			break;
		}
		case FAVORITES_LIST:
		case ADD_FAVORITE:
		case ADD_FOLDER:
			favorites(s, c);
			break;
		case REFRESH:
			files_refresh(f);
			break;
		case NAVIGATION: {
			uint8_t items[COUNT(nav)];
			unsigned n = nav_items(s, items);
			menu(s, c, items, n, nav_chosen);
			break;
		}
		case CLIPBOARD:
			menu(s, c, clip, COUNT(clip), clip_chosen);
			break;
		case FULL:
			f->prefs.full ^= 1;
			fw89_screen_rebuild(s);
			break;
		case COPY:
		case MOVE:
		case COPY_TO:
		case MOVE_TO:
			if (item && ((c == COPY || c == COPY_TO) || writable))
				files_transfer(s, c == COPY || c == COPY_TO ? FOP_COPY : FOP_MOVE,
				        c == COPY_TO || c == MOVE_TO);
			break;
		case ZIP_CLIP:
			if (writable)
				files_zip_clip(s);
			break;
		case PASTE:
			if (writable)
				files_paste(s);
			break;
		case NEW_FILE:
			if (writable)
				files_new_file(s);
			break;
		case NEW_DIR:
			if (writable)
				files_new_dir(s);
			break;
		case PROPERTIES:
		case DELETE:
		case RENAME:
			if (item)
				files_option(s, labels[c]);
			break;
		default:
			break;
	}
}
static const uint8_t more[] = {MARK, VIEW, NAVIGATION, SORT, CLIPBOARD, NEW_FILE, SETTINGS};
static unsigned extras(fw89_screen *s, uint8_t *out) {
	struct files_folder *d = fw89_screen_data(s);
	unsigned n = 0;
	for (unsigned i = 0; i < COUNT(more); i++) {
		if (!d->n && more[i] == MARK)
			continue;
		if (more[i] == NEW_FILE && (d->err || !files_drive_ready(files_drive_of(d->path)) ||
		                                   files_drive_readonly(files_drive_of(d->path))))
			continue;
		out[n++] = more[i];
	}
	return n;
}
unsigned files_more(fw89_screen *s, const char **items) {
	uint8_t list[COUNT(more)];
	unsigned n = extras(s, list);
	for (unsigned i = 0; i < n; i++)
		items[i] = labels[list[i]];
	return n;
}
void files_extra(fw89_screen *s, int index) {
	uint8_t list[COUNT(more)];
	if ((unsigned)index < extras(s, list))
		run(s, list[index]);
}
bool files_shortcut(fw89_screen *s, const struct fw89_key *k) {
	const uint8_t *tap = files_of(s)->prefs.bindings[0], *hold = files_of(s)->prefs.bindings[1];
	struct files_folder *d = fw89_screen_data(s);
	if (k->type == FW89_KEY_PRESS)
		d->pending = 0;
	if (k->code < FW89_KEY_CODE_0 || k->code > FW89_KEY_CODE_HASH) {
		if (k->type != FW89_KEY_PRESS)
			return false;
		if (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT)
			run(s, k->role == FW89_KEY_ROLE_LEFT ? PREV : NEXT);
		else if (k->role == FW89_KEY_ROLE_SEND)
			run(s, PASTE);
		else
			return false;
		return true;
	}
	unsigned key = k->code - FW89_KEY_CODE_0;
	if (k->code == FW89_KEY_CODE_HASH) {
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_LONG_PRESS)
			run(s, k->type == FW89_KEY_PRESS ? tap[key] : hold[key]);
	} else if (k->type == FW89_KEY_PRESS) {
		if (hold[key] == COUNT_COMMANDS)
			run(s, tap[key]);
		else
			d->pending = k->code;
	} else if (d->pending == k->code && (k->type == FW89_KEY_RELEASE || k->type == FW89_KEY_LONG_PRESS)) {
		d->pending = 0;
		run(s, k->type == FW89_KEY_RELEASE ? tap[key] : hold[key]);
	}
	return true;
}
