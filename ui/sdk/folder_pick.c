/* SPDX-License-Identifier: MIT */
/* The folder and file picker (fw89/ui.h, "Folder and file picker"; doc/ui/README.md): built on
 * the SDK's own screens, lists and editor, for any app. And the screenshot location (fw89/fs.h),
 * which Settings chooses with it. */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/ui.h>
#include <fw89/system/fs.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <fw89/fw89.h>

#include "ui/size.h"

#define PATH_MAX_PICK 256

enum {
	DRIVE_PHONE,
	DRIVE_CARD,
	DRIVES
};

static const char *const roots[DRIVES] = {FW89_FOLDER_PHONE, FW89_FOLDER_CARD};

struct item {
	char *name;
	bool dir;
};

struct pick {
	char title[64], select[32], reset[64], reset_sub[96];
	bool has_reset, new_folder, files, pictures; /* pictures: no other files */
	bool (*done)(fw89_screen *s, const char *path, void *ctx);
	void *ctx;
	char at[PATH_MAX_PICK]; /* the folder shown; "" for the drives */
	struct item *items;     /* its sub-folders, then its files when they are chosen */
	unsigned nitems;
	char focus[256]; /* a sub-folder to focus at the next build */
	int sub, card;   /* the card's events, its last state */
};

static struct pick *pick_of(fw89_screen *s) {
	return fw89_screen_data(s);
}

static int drive_of(const char *path) {
	for (int d = 0; d < DRIVES; d++)
		if (fw89_path_is_within(path, roots[d]))
			return d;
	return -1;
}

static bool card_in(void) {
	struct fw89_status st;
	fw89_status_get(&st);
	return st.card == FW89_CARD_MOUNTED;
}

static bool drive_ready(int d) {
	return d == DRIVE_PHONE || (d == DRIVE_CARD && card_in());
}

static const char *drive_name(int d) {
	return fw89_tr(d == DRIVE_CARD ? "files.card" : "files.phone");
}

static bool is_dir(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

void fw89_folder_display(char *buf, size_t len, const char *path) {
	int d = drive_of(path);
	if (d < 0)
		snprintf(buf, len, "%s", path);
	else
		snprintf(buf, len, "%s%s", drive_name(d), path + strlen(roots[d]));
}

static void free_items(struct pick *p) {
	for (unsigned i = 0; i < p->nitems; i++)
		free(p->items[i].name);
	free(p->items);
	p->items = NULL;
	p->nitems = 0;
}

static int by_collate(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	if (x->dir != y->dir)
		return x->dir ? -1 : 1;
	return fw89_name_compare(x->name, y->name);
}

static void load_items(struct pick *p) {
	char path[PATH_MAX_PICK];
	struct stat st;
	unsigned cap = 0;
	free_items(p);
	DIR *d = opendir(p->at);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		/* Hidden entries (".Shot-….part", FW89's own ".fw89…") are not offered. */
		if (de->d_name[0] == '.')
			continue;
		if (snprintf(path, sizeof(path), "%s/%s", p->at, de->d_name) >= (int)sizeof(path) ||
		        stat(path, &st) != 0 || !(S_ISDIR(st.st_mode) || (p->files && S_ISREG(st.st_mode))))
			continue;
		if (p->pictures && !S_ISDIR(st.st_mode) && fw89_file_get_kind(path) != FW89_FILE_PICTURE)
			continue;
		if (p->nitems == cap) {
			cap = cap ? cap * 2 : 16;
			struct item *more = realloc(p->items, cap * sizeof(*more));
			if (!more)
				break;
			p->items = more;
		}
		struct item *it = &p->items[p->nitems];
		it->dir = S_ISDIR(st.st_mode);
		if (!(it->name = strdup(de->d_name)))
			break;
		p->nitems++;
	}
	closedir(d);
	if (p->nitems > 1)
		qsort(p->items, p->nitems, sizeof(p->items[0]), by_collate);
}

/* Rows of a folder: Up, New folder (if offered), then the sub-folders and files. */
static unsigned first_item(const struct pick *p) {
	return p->new_folder ? 2 : 1;
}

/* The drive list: the reset row (if any), the phone, the card while it is in. */
static unsigned drive_rows(const struct pick *p) {
	return (p->has_reset ? 1u : 0u) + (card_in() ? 2u : 1u);
}

static int row_drive(const struct pick *p, unsigned row) {
	if (p->has_reset)
		return row == 0 ? -1 : (int)row - 1;
	return (int)row;
}

static void drive_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char subs[DRIVES][48];
	struct pick *p = pick_of(s);
	int d = row_drive(p, i);
	if (d < 0) {
		r->icon = FW89_ICON_REPEAT;
		r->label = p->reset;
		r->second_line = p->reset_sub[0] ? p->reset_sub : NULL;
		r->second_line_scrolls = true;
		return;
	}
	uint64_t avail, total;
	r->icon = d == DRIVE_CARD ? FW89_ICON_SIM_CARD : FW89_ICON_DEVICE_MOBILE;
	r->label = drive_name(d);
	if (fw89_fs_space(roots[d], &avail, &total, NULL)) {
		ui_free_text(subs[d], sizeof(subs[d]), avail);
		r->second_line = subs[d];
	}
}

static void item_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct pick *p = pick_of(s);
	if (i == 0) {
		r->icon = FW89_ICON_ARROW_UP;
		r->label = fw89_tr("files.up");
		return;
	}
	if (p->new_folder && i == 1) {
		r->icon = FW89_ICON_FOLDER_SIMPLE_PLUS;
		r->label = fw89_tr("files.new_folder");
		return;
	}
	const struct item *it = &p->items[i - first_item(p)];
	r->label = it->name;
	r->label_scrolls = true;
	if (!it->dir) {
		r->icon = fw89_file_get_kind(it->name) == FW89_FILE_PICTURE ? FW89_ICON_FILE_IMAGE
		                                                        : FW89_ICON_FILE;
		return;
	}
	r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
	r->accent_icon = true;
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void build(fw89_screen *s) {
	struct pick *p = pick_of(s);
	char path[PATH_MAX_PICK];
	/* The card went, or the folder was removed meanwhile: back to what is left of it. */
	if (p->at[0] && !drive_ready(drive_of(p->at)))
		p->at[0] = '\0';
	while (p->at[0] && !is_dir(p->at)) {
		int d = drive_of(p->at);
		if (d < 0 || !strcmp(p->at, roots[d]))
			p->at[0] = '\0';
		else
			p->at[fw89_path_parent_length(p->at)] = '\0';
	}
	fw89_screen_set_title(s, p->title);
	if (!p->at[0]) {
		free_items(p);
		fw89_screen_set_list(s, drive_rows(p), FW89_ROW_DOUBLE, drive_row, 0);
		fw89_list_set_path_line(s, fw89_tr("files.choose_drive"));
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
		return;
	}
	load_items(p);
	unsigned focus = 0;
	for (unsigned i = 0; p->focus[0] && i < p->nitems; i++)
		if (!strcmp(p->items[i].name, p->focus))
			focus = first_item(p) + i;
	p->focus[0] = '\0';
	fw89_folder_display(path, sizeof(path), p->at);
	fw89_screen_set_list(s, p->nitems + first_item(p), FW89_ROW_SINGLE, item_row, focus);
	fw89_list_set_path_line(s, path);
	fw89_screen_set_softkeys(s, p->files ? NULL : p->select,
	        p->files ? FW89_ICON_CHECK : FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
}

static void go(fw89_screen *s, const char *at) {
	struct pick *p = pick_of(s);
	char tmp[PATH_MAX_PICK];
	snprintf(tmp, sizeof(tmp), "%s", at);
	snprintf(p->at, sizeof(p->at), "%s", tmp);
	fw89_list_set_focused_row(s, 0);
	fw89_screen_rebuild(s);
}

static void up(fw89_screen *s) {
	struct pick *p = pick_of(s);
	if (!p->at[0])
		return;
	const char *name = fw89_path_file_name(p->at);
	snprintf(p->focus, sizeof(p->focus), "%s", name);
	int d = drive_of(p->at);
	if (d < 0 || !strcmp(p->at, roots[d])) {
		go(s, "");
		return;
	}
	char parent[PATH_MAX_PICK];
	snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(p->at), p->at);
	snprintf(p->at, sizeof(p->at), "%s", parent);
	fw89_screen_rebuild(s);
}

static void finish(fw89_screen *s, const char *path) {
	struct pick *p = pick_of(s);
	if (p->done && !p->done(s, path, p->ctx))
		return;
	fw89_screen_pop(s);
}

/* --- New folder ----------------------------------------------------------------------------- */

static bool name_done(fw89_screen *e, const char *text, const char **why, void *context) {
	(void)context;
	static char err[96];
	fw89_screen *s = fw89_screen_data(e);
	struct pick *p = pick_of(s);
	char name[256], path[PATH_MAX_PICK];
	size_t a = 0, b = strlen(text);
	while (text[a] == ' ')
		a++;
	while (b > a && text[b - 1] == ' ')
		b--;
	if (b - a >= sizeof(name)) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	snprintf(name, sizeof(name), "%.*s", (int)(b - a), text + a);
	if (!name[0]) {
		*why = fw89_tr("files.name_empty");
		return false;
	}
	if (name[0] == '.' || !strcmp(name, "..")) {
		*why = fw89_tr("files.name_bad");
		return false;
	}
	if (drive_of(p->at) == DRIVE_PHONE && fw89_file_name_utf16_units(name) > FW89_FILE_NAME_MAX_UTF16_UNITS) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	for (unsigned i = 0; i < p->nitems; i++)
		if (fw89_name_equals(p->items[i].name, name)) {
			*why = fw89_tr("files.name_taken");
			return false;
		}
	if (snprintf(path, sizeof(path), "%s/%s", p->at, name) >= (int)sizeof(path)) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	if (drive_of(path) == DRIVE_CARD && !card_in()) {
		*why = fw89_tr("files.err_removed");
		return false;
	}
	if (mkdir(path, 0777) != 0) {
		snprintf(err, sizeof(err), "%s",
		        fw89_tr(errno == EEXIST          ? "files.name_taken"
		                : errno == ENAMETOOLONG ? "files.name_long"
		                : errno == ENOSPC       ? (drive_of(path) == DRIVE_CARD
		                                                   ? "files.err_card_full"
		                                                   : "files.err_phone_full")
		                                        : "files.cant_create"));
		*why = err;
		return false;
	}
	fw89_toast_show(fw89_tr("files.folder_created"), FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL);
	/* The new folder opens, ready to be chosen. */
	snprintf(p->at, sizeof(p->at), "%s", path);
	fw89_list_set_focused_row(s, 0);
	fw89_screen_rebuild(s);
	return true;
}

static void new_folder(fw89_screen *s) {
	struct pick *p = pick_of(s);
	struct fw89_editor_definition def = {.title = fw89_tr("files.new_folder"),
	        .text = "",
	        .extension = "",
	        .max_characters = drive_of(p->at) == DRIVE_PHONE ? FW89_FILE_NAME_MAX_UTF16_UNITS : 255,
	        .kind = FW89_EDITOR_FILE_NAME,
	        .done = name_done};
	fw89_editor_push(fw89_screen_app(s), &def, s);
}

/* --- Keys ----------------------------------------------------------------------------------- */

static void activate(fw89_screen *s, unsigned row) {
	struct pick *p = pick_of(s);
	char next[PATH_MAX_PICK];
	if (!p->at[0]) {
		int d = row_drive(p, row);
		if (d < 0)
			finish(s, NULL);
		else if (drive_ready(d))
			go(s, roots[d]);
		return;
	}
	if (row == 0) {
		up(s);
	} else if (p->new_folder && row == 1) {
		new_folder(s);
	} else if (row - first_item(p) < p->nitems) {
		const struct item *it = &p->items[row - first_item(p)];
		if (snprintf(next, sizeof(next), "%s/%s", p->at, it->name) >= (int)sizeof(next))
			return;
		if (it->dir)
			go(s, next);
		else
			finish(s, next);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct pick *p = pick_of(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	switch (k->role) {
		case FW89_KEY_ROLE_SOFT_LEFT:
			if (!p->at[0] || p->files)
				return false;
			if (!is_dir(p->at)) {
				fw89_screen_rebuild(s);
				return true;
			}
			finish(s, p->at);
			return true;
		case FW89_KEY_ROLE_LEFT:
			up(s);
			return true;
		case FW89_KEY_ROLE_RIGHT:
			if (p->at[0] && fw89_list_focused_row(s) >= first_item(p))
				activate(s, fw89_list_focused_row(s));
			return true;
		default:
			return false;
	}
}

static const char *where(fw89_screen *s) {
	return pick_of(s)->title;
}

static void on_card(const struct fw89_event *ev, void *ctx) {
	fw89_screen *s = ctx;
	struct pick *p = pick_of(s);
	if (ev->data.card.state == p->card)
		return;
	p->card = ev->data.card.state;
	if (p->at[0] && drive_of(p->at) != DRIVE_CARD)
		return;
	unsigned row = fw89_list_focused_row(s);
	if (p->at[0] && row >= first_item(p) && row - first_item(p) < p->nitems)
		snprintf(p->focus, sizeof(p->focus), "%s", p->items[row - first_item(p)].name);
	fw89_screen_rebuild(s);
}

static void destroy(fw89_screen *s) {
	struct pick *p = pick_of(s);
	fw89_event_unsubscribe(p->sub);
	free_items(p);
	free(p);
}

static const struct fw89_screen_definition pick_def = {.id = "folder-pick",
        .build = build,
        .key = key,
        .row_chosen = activate,
        .destroy = destroy,
        .switcher_subtitle = where};

static fw89_screen *push(fw89_app *app, const struct fw89_folder_picker *def, void *ctx, bool files,
        bool pictures) {
	struct pick *p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	snprintf(p->title, sizeof(p->title), "%s", def->title ? def->title : "");
	snprintf(p->select, sizeof(p->select), "%s", def->choose_label ? def->choose_label : fw89_tr("ui.save_here"));
	p->files = files;
	p->pictures = pictures;
	p->has_reset = def->default_label && !files;
	snprintf(p->reset, sizeof(p->reset), "%s", def->default_label ? def->default_label : "");
	snprintf(p->reset_sub, sizeof(p->reset_sub), "%s", def->default_subtitle ? def->default_subtitle : "");
	p->new_folder = def->can_create_folder && !files;
	p->done = def->chosen;
	p->ctx = ctx;
	if (def->start_folder && drive_of(def->start_folder) >= 0)
		snprintf(p->at, sizeof(p->at), "%s", def->start_folder);
	struct fw89_status st;
	fw89_status_get(&st);
	p->card = st.card;
	fw89_screen *s = fw89_screen_push(app, &pick_def, p);
	if (!s)
		free(p);
	else
		p->sub = fw89_event_subscribe(app, FW89_EVENT_CARD, on_card, s);
	return s;
}

fw89_screen *fw89_folder_picker_push(fw89_app *app, const struct fw89_folder_picker *def, void *ctx) {
	return push(app, def, ctx, false, false);
}

fw89_screen *fw89_file_pick(fw89_app *app, const struct fw89_folder_picker *def, void *ctx) {
	return push(app, def, ctx, true, false);
}

fw89_screen *fw89_picture_pick(fw89_app *app, const struct fw89_folder_picker *def, void *ctx) {
	return push(app, def, ctx, true, true);
}

/* --- The screenshot location ------------------------------------------------------------------ */

enum {
	SHOT_FOLDER = 1
};

static const struct fw89_setting shot_keys[] = {
        {SHOT_FOLDER, FW89_SETTING_STRING, "folder", 0, 0, 0, PATH_MAX_PICK, ""},
};
static const struct fw89_settings_definition shot_def = {"screenshots", 1, shot_keys, 1};

void fw89_screenshot_get_chosen_folder(char *buf, size_t len) {
	fw89_settings *st;
	fw89_settings_open(&shot_def, &st);
	if (len)
		buf[0] = '\0';
	if (st) {
		fw89_settings_get_string(st, SHOT_FOLDER, buf, len);
		fw89_settings_close(st);
	}
}

int fw89_screenshot_get_folder(char *buf, size_t len) {
	char chosen[PATH_MAX_PICK];
	fw89_screenshot_get_chosen_folder(chosen, sizeof(chosen));
	if (chosen[0] && drive_ready(drive_of(chosen)) && is_dir(chosen)) {
		snprintf(buf, len, "%s", chosen);
		return 1;
	}
	snprintf(buf, len, "%s/Screenshots", card_in() ? FW89_FOLDER_CARD : FW89_FOLDER_PHONE);
	return chosen[0] ? -1 : 0;
}

int fw89_screenshot_set_folder(const char *path) {
	fw89_settings *st;
	fw89_settings_open(&shot_def, &st);
	if (!st)
		return -errno;
	int ret = fw89_settings_set_string(st, SHOT_FOLDER, path ? path : "");
	fw89_settings_close(st);
	return ret;
}

fw89_screen *fw89_file_picker_push(fw89_app *app, const struct fw89_file_picker *def, void *ctx) {
	if (!app || !def || !def->chosen)
		return NULL;
	struct fw89_folder_picker pick = {.title = def->title, .start_folder = def->start_folder,
	        .chosen = def->chosen};
	return fw89_file_pick(app, &pick, ctx);
}

int fw89_format_path(const char *path, char *buf, size_t len) {
	if (!path || !buf || !len)
		return -EINVAL;
	int d = drive_of(path);
	int n = d < 0 ? snprintf(buf, len, "%s", path)
	              : snprintf(buf, len, "%s%s", drive_name(d), path + strlen(roots[d]));
	return n < 0 || (size_t)n >= len ? -ENOSPC : 0;
}
