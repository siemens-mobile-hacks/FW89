/* SPDX-License-Identifier: MIT */
/* Folder commands. Menus and the keypad use the same actions. */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "files.h"

#define VERSION   2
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
	return memchr(path, 0, FOP_PATH_MAX) &&
	       (!*path || (files_drive_of(path) != DRIVE_NONE && !strstr(path, "/..") &&
	                          !strstr(path, "//")));
}
static bool complete(const char *path, void *ctx) {
	(void)ctx;
	struct stat st;
	return !stat(path, &st) && st.st_size == (off_t)sizeof(struct files_prefs);
}
void files_prefs_load(struct files *f) {
	struct files_prefs *p = &f->prefs;
	{
		int fd = fw89_fs_open(FW89_DIR_APPS "/files.prefs", complete, NULL);
		if (fd >= 0) {
			bool ok =
			        read(fd, p, sizeof(*p)) == sizeof(*p) && p->version == VERSION && p->active < 2;
			close(fd);
			for (int i = 0; i < 2; i++) {
				struct panel *v = p->panels + i;
				ok = ok && valid_path(v->path) && memchr(v->name, 0, sizeof(v->name)) &&
				     memchr(v->mask, 0, sizeof(v->mask)) && v->sort <= MODIFIED && v->reverse < 2 &&
				     v->view <= GALLERY;
				if (!p->restore)
					v->path[0] = v->name[0] = 0;
			}
			for (int i = 0; i < FAVORITES; i++)
				ok = ok && valid_path(p->favorites[i].path) &&
				     memchr(p->favorites[i].name, 0, sizeof(p->favorites[i].name));
			if (ok) {
				for (unsigned j = 0; j < 2; j++)
					for (unsigned i = 0; i < 12; i++)
						if (p->bindings[j][i] > COUNT_COMMANDS)
							p->bindings[j][i] = defaults[j][i];
				f->prefs_stamp = stamp(p);
				return;
			}
		}
	}
	memset(p, 0, sizeof(*p));
	p->version = VERSION;
	memcpy(p->bindings, defaults, sizeof(defaults));
	f->prefs_stamp = stamp(p);
}
void files_prefs_save(struct files *f) {
	char path[128];
	if (!f->prefs.restore)
		for (unsigned i = 0; i < 2; i++) {
			memset(f->prefs.panels[i].path, 0, sizeof(f->prefs.panels[i].path));
			memset(f->prefs.panels[i].name, 0, sizeof(f->prefs.panels[i].name));
		}
	if (stamp(&f->prefs) == f->prefs_stamp)
		return;
	if (f->prefs.version == VERSION && !fw89_fs_app_path("files", "prefs", path, sizeof(path)))
		fw89_fs_replace(path, &f->prefs, sizeof(f->prefs));
}

static const char *next_char(const char *s) {
	if (*s)
		while (((unsigned char)*++s & 192) == 128) {
		}
	return s;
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
		} else if (*pattern && tolower((unsigned char)*pattern) == tolower((unsigned char)*name)) {
			pattern++;
			name++;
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
        "files.preferences", "files.keys", "files.full", "files.zip_queue"};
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
static const char *label(fw89_screen *s, unsigned c) {
	return memcmp(files_of(s)->prefs.bindings[0], defaults[0], 12) ? plain(c) : tr(c);
}
static const char *const digits[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "#"};
static void key_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct files_prefs *p = &files_of(s)->prefs;
	if (i == COUNT(digits)) {
		r->label = fw89_tr("keys.reset");
		return;
	}
	r->kind = FW89_ROW_KEY;
	r->label = digits[i];
	r->sub = plain(p->bindings[0][i]);
	r->value = plain(p->bindings[1][i]);
}
static void keys_build(fw89_screen *s) {
	fw89_title(s, tr(HELP));
	fw89_list(s, COUNT(digits) + 1, -1, key_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static void assign(fw89_screen *s, unsigned cmd) {
	struct files *f = files_of(s);
	f->prefs.bindings[f->hold][f->binding] = cmd;
	fw89_screen_rebuild(s);
}
static void action_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = plain(i);
}
static void actions_build(fw89_screen *s) {
	struct files *f = files_of(s);
	fw89_title(s, fw89_tr(f->hold ? "keys.hold" : "keys.press"));
	fw89_list(s, COUNT_COMMANDS + 1, FW89_ROW_SINGLE, action_row,
	        f->prefs.bindings[f->hold][f->binding]);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}
static void action_chosen(fw89_screen *s, unsigned i) {
	assign(s, i);
	fw89_screen_pop(s);
}
static const struct fw89_screen_def actions_def = {
        .id = "binding", .build = actions_build, .activate = action_chosen};
static void press_chosen(fw89_screen *s, int i) {
	if (i < 0)
		return;
	files_of(s)->hold = i;
	fw89_screen_push(fw89_screen_app(s), &actions_def, NULL);
}
static void reset_keys(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	memcpy(files_of(s)->prefs.bindings, defaults, sizeof(defaults));
	fw89_screen_rebuild(s);
}
static void key_chosen(fw89_screen *s, unsigned i) {
	if (i == COUNT(digits)) {
		struct fw89_dialog dlg = {.title = fw89_tr("keys.reset_ask"),
		        .text = fw89_tr("keys.reset_text"),
		        .left = fw89_tr("ui.ok"),
		        .right = fw89_tr("ui.cancel"),
		        .done = reset_keys};
		fw89_dialog_show(s, &dlg);
		return;
	}
	files_of(s)->binding = i;
	const char *items[] = {fw89_tr("keys.press"), fw89_tr("keys.hold")};
	fw89_sheet(s, digits[i], items, 2, 0, press_chosen);
}
static const struct fw89_screen_def keys_def = {
        .id = "shortcuts", .build = keys_build, .activate = key_chosen};
static void run(fw89_screen *s, int c);
static void menu(fw89_screen *s, int title, const uint8_t *cmd, unsigned n,
        void (*done)(fw89_screen *, int)) {
	const char *items[16];
	for (unsigned i = 0; i < n; i++)
		items[i] = label(s, cmd[i]);
	fw89_sheet(s, tr(title), items, n, 0, done);
}

static bool target(fw89_screen *s, char *path) {
	struct files_folder *d = fw89_screen_ctx(s);
	unsigned i = files_focus(s);
	if (i < d->n)
		return !fw89_path_join(path, FOP_PATH_MAX, d->path, d->e[i].name);
	strcpy(path, d->path);
	return true;
}
static void change_drive(fw89_screen *s, int step) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_ctx(s);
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
static void set_mask(struct files_folder *d, const char *mask) {
	snprintf(d->panel->mask, sizeof(d->panel->mask), "%s", mask);
	d->stale = true;
	fw89_screen_rebuild(d->screen);
}
static bool mask_done(fw89_screen *s, const char *text, const char **why) {
	if (strlen(text) >= 64) {
		*why = fw89_tr("files.name_long");
		return false;
	}
	set_mask(fw89_screen_ctx(s), text);
	return true;
}
static void filter_confirm(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	struct files_folder *d = fw89_screen_ctx(s);
	if (d->selecting)
		files_select_end(s);
	struct fw89_editor_def def = {
	        .title = tr(FILTER), .text = d->panel->mask, .max = 63, .done = mask_done};
	fw89_editor_push(files_of(s)->app, &def, d);
}
static void view_chosen(fw89_screen *s, int i) {
	if (i < 0)
		return;
	struct files_folder *d = fw89_screen_ctx(s);
	d->panel->view = i;
	if (i != GALLERY)
		files_grid_cancel(d);
	fw89_screen_rebuild(s);
}
static void sort_chosen(fw89_screen *s, int i) {
	struct files_folder *d = fw89_screen_ctx(s);
	if (i < 0)
		return;
	if (i == 5) {
		run(s, FILTER);
		return;
	}
	if (i == 6) {
		set_mask(d, "");
		return;
	}
	if (i == 4)
		d->panel->reverse ^= 1;
	else
		d->panel->sort = i;
	d->stale = true;
	fw89_screen_rebuild(s);
}

static bool favorite_edited(fw89_screen *s, const char *text, const char **why) {
	struct files *f = files_of(s);
	struct favorite *v = f->prefs.favorites + f->favorite;
	bool path = fw89_screen_ctx(s) != NULL;
	if (!*text || strlen(text) >= (path ? sizeof(v->path) : sizeof(v->name)) ||
	        (path && (files_drive_of(text) == DRIVE_NONE || strstr(text, "/..")))) {
		*why = fw89_tr("files.name_bad");
		return false;
	}
	strcpy(path ? v->path : v->name, text);
	return true;
}
static void favorite_action(fw89_screen *s, int i) {
	struct files *f = files_of(s);
	unsigned n = f->favorite;
	struct favorite *v = f->prefs.favorites + n;
	if (i == 0) {
		struct stat st;
		if (stat(v->path, &st))
			files_error(s, labels[FAVORITES_LIST], -errno, files_drive_of(v->path));
		else if (S_ISDIR(st.st_mode))
			files_navigate(s, v->path, NULL);
		else
			files_open_file(s, v->path);
	} else if (i == 1 || i == 2) {
		struct fw89_editor_def def = {.title = i == 1 ? tr(RENAME) : tr(PATH),
		        .text = i == 1 ? v->name : v->path,
		        .max = i == 1 ? 79 : 255,
		        .done = favorite_edited};
		fw89_editor_push(f->app, &def, i == 1 ? NULL : v);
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
	f->favorite = i;
	const char *items[] = {fw89_tr("files.open"), tr(RENAME), tr(PATH), fw89_tr("files.move_up"),
	        fw89_tr("files.remove_link")};
	fw89_sheet(s, f->prefs.favorites[i].name, items, COUNT(items), 0, favorite_action);
}
static void favorites(fw89_screen *s, int c) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_ctx(s);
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
		if (n < FAVORITES)
			items[n++] = tr(ADD_FOLDER);
		if (n > 1)
			items[n++] = fw89_tr("files.remove_faves");
		fw89_sheet(s, label(s, c), items, n, 0, favorite_choose);
	} else if (n == FAVORITES)
		fw89_error(fw89_tr("files.limit"));
	else {
		struct favorite *v = f->prefs.favorites + n;
		strcpy(v->path, path);
		const char *name = fw89_path_name(path);
		size_t len = strlen(name);
		if (len >= sizeof(v->name)) {
			len = sizeof(v->name) - 1;
			while (len && ((unsigned char)name[len] & 192) == 128)
				len--;
		}
		memcpy(v->name, name, len);
		v->name[len] = 0;
		fw89_toast(tr(FAVORITES_LIST), FW89_ICON_CHECK);
	}
}

static const uint8_t nav[] = {SWITCH, FAVORITES_LIST, ADD_FAVORITE, ADD_FOLDER, UP, DOWN, FIRST,
        ROOT, PREV, NEXT, PATH, COPY_PATH, DRIVE, REFRESH};
static const uint8_t clip[] = {COPY, MOVE, PASTE, CLIPBOARD, COPY_TO, MOVE_TO, ZIP_CLIP};
static void nav_chosen(fw89_screen *s, int i) {
	if (i >= 0)
		run(s, nav[i]);
}
static void clip_chosen(fw89_screen *s, int i) {
	if (i == 3)
		files_clipboard(s);
	else if (i >= 0)
		run(s, clip[i]);
}
static void preferences(fw89_screen *s, int i) {
	struct files *f = files_of(s);
	if (i < 0)
		return;
	if (i == 10) {
		f->prefs.keep_lit ^= 1;
		return;
	}
	if (i == 0)
		f->prefs.restore ^= 1;
	else if (i == 1)
		f->prefs.wrap ^= 1;
	else if (i == 2)
		f->prefs.full ^= 1;
	else if (i == 6) {
		run(s, HELP);
		return;
	} else if (i >= 7) {
		if (i == 9)
			f->prefs.hidden = f->prefs.hidden ? 0 : 6;
		else
			f->prefs.hidden ^= i == 7 ? 2 : 4;
		files_refresh(f);
		return;
	} else
		f->prefs.drives ^= 1u << (i == 3 ? DRIVE_CACHE : i == 4 ? DRIVE_CONFIG : DRIVE_CARD);
	fw89_screen_rebuild(s);
}
static void run(fw89_screen *s, int c) {
	struct files *f = files_of(s);
	struct files_folder *d = fw89_screen_ctx(s);
	unsigned at = files_focus(s);
	bool item = at < d->n;
	int drive = files_drive_of(d->path);
	bool writable = !d->err && files_drive_ready(drive) && !files_drive_readonly(drive);
	switch (c) {
		case MARK:
			if (item) {
				files_mark(s, at);
				if (at + 1 < d->n || f->prefs.wrap)
					files_go(s, (at + 1) % d->n);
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
			                           : (fw89_ui_size(FW89_SIZE_SCREEN_H) < 200 ? 3 : 5) *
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
		case HELP:
			fw89_screen_push(f->app, &keys_def, NULL);
			break;
		case PATH:
		case COPY_PATH:
		case DRIVE: {
			char text[FOP_PATH_MAX];
			if (c == DRIVE) {
				uint64_t avail, total;
				if (!files_space(drive, &avail, &total, NULL) || !total || avail > total) {
					fw89_error(fw89_tr("files.read_only"));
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
				if (target(s, text) && !fw89_copy_text(text))
					fw89_toast(tr(c), FW89_ICON_CHECK);
				return;
			} else
				strcpy(text, d->path);
			struct fw89_dialog dialog = {.title = c == DRIVE ? files_drive_name(drive) : tr(c),
			        .text = text,
			        .right = fw89_tr("ui.ok")};
			fw89_dialog_show(s, &dialog);
			break;
		}
		case VIEW: {
			const char *items[] = {
			        fw89_tr("files.extended"), fw89_tr("files.compact"), fw89_tr("files.gallery")};
			fw89_sheet(s, tr(c), items, 3, d->panel->view, view_chosen);
			break;
		}
		case SORT: {
			const char *items[] = {fw89_tr("files.name_label"), fw89_tr("files.extension"),
			        fw89_tr("files.size"), fw89_tr("files.modified"),
			        fw89_tr(d->panel->reverse ? "files.ascending" : "files.descending"), tr(FILTER),
			        fw89_tr("files.clear_filter")};
			fw89_sheet(s, tr(c), items, d->panel->mask[0] ? 7 : 6, d->panel->sort, sort_chosen);
			break;
		}
		case FILTER:
			if (!d->marked)
				filter_confirm(s, true);
			else {
				struct fw89_dialog dialog = {.title = tr(c),
				        .text = fw89_tr("files.clear_marks"),
				        .left = fw89_tr("ui.ok"),
				        .right = fw89_tr("ui.cancel"),
				        .done = filter_confirm};
				fw89_dialog_show(s, &dialog);
			}
			break;
		case FAVORITES_LIST:
		case ADD_FAVORITE:
		case ADD_FOLDER:
			favorites(s, c);
			break;
		case REFRESH:
			files_refresh(f);
			break;
		case NAVIGATION:
			menu(s, c, nav, COUNT(nav), nav_chosen);
			break;
		case CLIPBOARD:
			menu(s, c, clip, COUNT(clip), clip_chosen);
			break;
		case SETTINGS: {
			char names[3][80];
			static const unsigned drives[] = {DRIVE_CACHE, DRIVE_CONFIG, DRIVE_CARD};
			for (unsigned i = 0; i < COUNT(drives); i++)
				snprintf(names[i], sizeof(names[i]), "%s %s",
				        f->prefs.drives & (1u << drives[i]) ? "[ ]" : "[x]",
				        files_drive_name(drives[i]));
			const char *items[] = {fw89_tr(f->prefs.restore ? "files.no_restore" : "files.restore"),
			        fw89_tr(f->prefs.wrap ? "files.no_wrap" : "files.wrap"), tr(FULL), names[0],
			        names[1], names[2], tr(HELP),
			        fw89_tr(f->prefs.hidden & 2 ? "files.show_hidden" : "files.hide_hidden"),
			        fw89_tr(f->prefs.hidden & 4 ? "files.show_system" : "files.hide_system"),
			        fw89_tr(f->prefs.hidden ? "files.show_both" : "files.hide_both"),
			        fw89_tr(f->prefs.keep_lit ? "files.auto_light" : "files.keep_lit")};
			fw89_sheet(s, tr(c), items, COUNT(items), 0, preferences);
			break;
		}
		case FULL:
			preferences(s, 2);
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
static const uint8_t more[] = {MARK, INVERT, VIEW, NAVIGATION, SORT, CLIPBOARD, NEW_FILE, SETTINGS};
static unsigned extras(fw89_screen *s, uint8_t *out) {
	struct files_folder *d = fw89_screen_ctx(s);
	unsigned n = 0;
	for (unsigned i = 0; i < COUNT(more); i++) {
		if (!d->n && (more[i] == MARK || more[i] == INVERT))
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
		items[i] = label(s, list[i]);
	return n;
}
void files_extra(fw89_screen *s, int index) {
	uint8_t list[COUNT(more)];
	if ((unsigned)index < extras(s, list))
		run(s, list[index]);
}
bool files_shortcut(fw89_screen *s, const struct fw89_key *k) {
	const uint8_t *tap = files_of(s)->prefs.bindings[0], *hold = files_of(s)->prefs.bindings[1];
	struct files_folder *d = fw89_screen_ctx(s);
	if (k->type == FW89_KEY_PRESS)
		d->pending = 0;
	if (k->code < FW89_KC_NUM0 || k->code > FW89_KC_HASH) {
		if (k->type != FW89_KEY_PRESS)
			return false;
		if (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT)
			run(s, k->role == FW89_ROLE_LEFT ? PREV : NEXT);
		else if (k->role == FW89_ROLE_SEND)
			run(s, PASTE);
		else
			return false;
		return true;
	}
	unsigned key = k->code - FW89_KC_NUM0;
	if (k->code == FW89_KC_HASH) {
		if (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_LONG)
			run(s, k->type == FW89_KEY_PRESS ? tap[key] : hold[key]);
	} else if (k->type == FW89_KEY_PRESS) {
		if (hold[key] == COUNT_COMMANDS)
			run(s, tap[key]);
		else
			d->pending = k->code;
	} else if (d->pending == k->code && (k->type == FW89_KEY_RELEASE || k->type == FW89_KEY_LONG)) {
		d->pending = 0;
		run(s, k->type == FW89_KEY_RELEASE ? tap[key] : hold[key]);
	}
	return true;
}
