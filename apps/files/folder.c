/* SPDX-License-Identifier: MIT */
/* The folder screens (doc/ui/README.md, "folder", "folder-empty", "no-card"). */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include <fw89/program.h>

#include "install.h"

/* --- Reading a folder ----------------------------------------------------------------------- */

static void free_list(struct files_entry *e, unsigned n) {
	for (unsigned i = 0; i < n; i++)
		free(e[i].name);
	free(e);
}

static void free_entries(struct files_folder *d) {
	free_list(d->e, d->n);
	free(d->packages);
	d->packages = NULL;
	d->e = NULL;
	d->n = 0;
	d->marked = 0;
	d->selecting = false;
}

static const char *label(const struct files_entry *e) {
	return e->package ? e->package->title : e->name;
}

static int by_name(const void *pa, const void *pb) {
	const struct files_entry *a = pa, *b = pb;
	if (a->dir != b->dir)
		return a->dir ? -1 : 1;
	return fw89_collate(label(a), label(b));
}

static void find_packages(struct files_folder *d) {
	free(d->packages);
	const int n = fw89_store_packages(&d->packages);
	for (unsigned i = 0; i < d->n; i++)
		for (int k = 0; k < n; k++)
			if (!strcmp(d->e[i].name, d->packages[k].target)) {
				d->e[i].package = &d->packages[k];
				d->e[i].size = d->packages[k].size;
				d->e[i].sized = true;
			}
}

/*
 * The names and kinds from the directory alone: a stat() per entry searches the FAT directory
 * from its start each time, seconds for a few hundred long names on the S75's card
 * (doc/ui/README.md, "Opening a song"). Sizes are read for the rows shown.
 */
static int load(struct files_folder *d) {
	char p[FOP_PATH_MAX];
	unsigned cap = 0, was_n = 0;
	struct files_entry *was = NULL;
	if (d->marked) {
		was = d->e;
		was_n = d->n;
		d->e = NULL;
		d->n = 0;
	} else {
		bool selecting = d->selecting;
		free_entries(d);
		d->selecting = selecting;
	}
	d->stale = false;
	DIR *dir = opendir(d->path);
	if (!dir) {
		d->err = -errno;
		printf("files: open %s failed %d\n", d->path, d->err);
		free_list(was, was_n);
		free_entries(d);
		return d->err;
	}
	d->err = 0;
	struct dirent *de;
	/* readdir's NULL is the end or, with errno set, a failed read (the card gone). */
	while ((errno = 0, de = readdir(dir))) {
		struct stat st = {0};
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (snprintf(p, sizeof(p), "%s/%s", d->path, de->d_name) >= (int)sizeof(p))
			continue;
		bool known = de->d_type == DT_DIR || de->d_type == DT_REG;
		if (known)
			st.st_mode = de->d_type == DT_DIR ? S_IFDIR : S_IFREG;
		else if (stat(p, &st) != 0)
			continue;
		if (d->n == cap) {
			cap = cap ? cap * 2 : 32;
			struct files_entry *ne = realloc(d->e, cap * sizeof(*ne));
			if (!ne)
				break;
			d->e = ne;
		}
		struct files_entry *e = &d->e[d->n];
		if (!(e->name = strdup(de->d_name)))
			break;
		e->dir = S_ISDIR(st.st_mode);
		e->sized = e->dir || !known;
		e->unknown = false;
		e->size = e->dir ? 0 : (uint64_t)st.st_size;
		e->items = -1;
		e->more = false;
		e->icon = 0;
		e->package = NULL;
		e->marked = false;
		d->n++;
	}
	if (errno)
		printf("files: reading %s failed %d\n", d->path, -errno);
	closedir(dir);
	if (!strcmp(d->path, FILES_PACKAGES))
		find_packages(d);
	if (d->n > 1)
		qsort(d->e, d->n, sizeof(d->e[0]), by_name);
	if (was) {
		files_marks_keep(d, was, was_n);
		free_list(was, was_n);
	}
	return 0;
}

/* Counting is on the UI thread, for each folder shown. */
#define COUNT_MAX 500
#define COUNT_MS  400

static long long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000ll + t.tv_nsec / 1000000;
}

/* The items in DIR; *more if there are others that were not counted. */
static int32_t count_items(const char *dir, bool *more) {
	long long end = now_ms() + COUNT_MS;
	DIR *d = opendir(dir);
	int32_t n = 0;
	if (!d)
		return 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (n == COUNT_MAX || (n && n % 50 == 0 && now_ms() > end)) {
			*more = true;
			break;
		}
		n++;
	}
	closedir(d);
	return n;
}

void files_refresh(struct files *f) {
	for (struct files_folder *d = f->folders; d; d = d->next) {
		d->stale = true;
		fw89_screen_rebuild(d->screen);
	}
	if (f->front)
		fw89_screen_rebuild(f->front);
}

void files_card_changed(struct files *f) {
	files_refresh(f);
}

/* --- Folders -------------------------------------------------------------------------------- */

static struct files_folder *folder_of(fw89_screen *s) {
	return fw89_screen_ctx(s);
}

static void folder_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char sub[48];
	struct files_folder *d = folder_of(s);
	struct files_entry *e = &d->e[i];
	if (!e->icon) {
		/* A Siemens melody and a subtitle can both end in .srt. Probe visible rows once. */
		char path[FOP_PATH_MAX];
		const char *name = e->name;
		if (!e->dir && !strcasecmp(fw89_path_ext(name), "srt") &&
		        snprintf(path, sizeof(path), "%s/%s", d->path, name) < (int)sizeof(path))
			name = path;
		e->icon = files_icon(name, e->dir);
	}
	r->icon = e->marked ? FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL : e->icon;
	r->label = label(e);
	r->flags = FW89_ROW_DATA | (e->dir || e->marked ? FW89_ROW_ACCENT : 0);
	if (e->package) {
		const struct fw89_store_package *p = e->package;
		char size[24];
		if (!e->marked) {
			if (p->icon != FW89_ICON_NONE)
				r->icon = p->icon;
			else if (!p->app[0])
				r->icon = FW89_ICON_CARDS;
			r->app = p->app[0] ? p->app : NULL;
		}
		snprintf(sub, sizeof(sub), "%s%s%s", p->version, p->version[0] ? " · " : "",
		        files_entry_size(d, e, size, sizeof(size)));
		r->sub = sub;
		return;
	}
	if (e->dir) {
		if (e->items < 0) {
			char p[FOP_PATH_MAX];
			int n = snprintf(p, sizeof(p), "%s/%s", d->path, e->name);
			e->items = n < (int)sizeof(p) ? count_items(p, &e->more) : 0;
		}
		if (e->more) {
			char many[16];
			snprintf(many, sizeof(many), "%d", (int)e->items);
			r->sub = files_subst(sub, sizeof(sub), "files.items_over", "n", many);
		} else {
			r->sub = fw89_trn("files.items", e->items, sub, sizeof(sub));
		}
	} else {
		r->sub = files_entry_size(d, e, sub, sizeof(sub));
	}
}

const char *files_entry_size(
        const struct files_folder *d, struct files_entry *e, char *buf, size_t len) {
	char p[FOP_PATH_MAX];
	struct stat st;
	if (!e->sized) {
		e->unknown = snprintf(p, sizeof(p), "%s/%s", d->path, e->name) >= (int)sizeof(p) ||
		             stat(p, &st) != 0;
		if (!e->unknown)
			e->size = (uint64_t)st.st_size;
		e->sized = true;
	}
	buf[0] = '\0';
	if (!e->unknown)
		fw89_format_size(buf, len, e->size);
	return buf;
}

static const char *folder_title(struct files_folder *d) {
	int drive = files_drive_of(d->path);
	if (!strcmp(d->path, files_drive_root(drive)) || !strcmp(d->path, FILES_PACKAGES))
		return files_drive_name(drive);
	return fw89_path_name(d->path);
}

static void folder_build(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	char buf[96];
	files_front(s);
	fw89_title_data(s, folder_title(d));
	if (!files_drive_ready(files_drive_of(d->path))) {
		free_entries(d);
		d->stale = true;
		fw89_empty(s, FW89_ICON_SIM_CARD, fw89_tr("files.no_card"), fw89_tr("files.no_card_hint"));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (d->stale)
		load(d);
	if (d->err) {
		fw89_empty(s, FW89_ICON_FOLDER_OPEN, fw89_tr("files.cant_open"),
		        files_error_text(buf, sizeof(buf), d->err, files_drive_of(d->path)));
		fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (!d->n) {
		d->selecting = false;
		fw89_empty(s, FW89_ICON_FOLDER_OPEN, fw89_tr("files.folder_empty"),
		        fw89_tr("files.folder_empty_hint"));
		const char *options =
		        files_drive_readonly(files_drive_of(d->path)) ? NULL : fw89_tr("ui.options");
		fw89_softkeys(s, options, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	fw89_list(s, d->n, FW89_ROW_DOUBLE, folder_row, 0);
	if (d->focus_name[0]) {
		for (unsigned i = 0; i < d->n; i++)
			if (!strcmp(d->e[i].name, d->focus_name))
				fw89_list_set_focus(s, i);
		d->focus_name[0] = '\0';
	}
	if (d->selecting)
		fw89_title(s, files_marked_title(d, buf, sizeof(buf)));
	fw89_softkeys(s, fw89_tr("ui.options"), d->selecting ? FW89_ICON_CHECK_CIRCLE : FW89_ICON_CHECK,
	        fw89_tr(d->selecting ? "ui.done" : "ui.back"));
}

static bool folder_key(fw89_screen *s, const struct fw89_key *k) {
	if (files_busy(files_of(s)))
		return true;
	struct files_folder *d = folder_of(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_SOFT_RIGHT && d->selecting) {
		files_select_end(s);
		return true;
	}
	if (k->code == FW89_KC_HASH && d->n) {
		/* Marks one after the other: the next is in focus. */
		unsigned i = fw89_list_focus(s);
		files_mark(s, i);
		if (i + 1 < d->n)
			fw89_list_set_focus(s, i + 1);
		return true;
	}
	if (k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	if (files_drive_ready(files_drive_of(d->path)) && !d->err)
		files_options(s);
	return true;
}

void files_open_entry(fw89_screen *s, unsigned row) {
	struct files_folder *d = folder_of(s);
	char p[FOP_PATH_MAX];
	if (row >= d->n)
		return;
	struct files_entry *e = &d->e[row];
	if (snprintf(p, sizeof(p), "%s/%s", d->path, e->name) >= (int)sizeof(p))
		return;
	if (e->dir)
		files_push_folder(fw89_screen_app(s), p);
	else
		files_open_file(s, p);
}

static void folder_activate(fw89_screen *s, unsigned row) {
	if (folder_of(s)->selecting)
		files_mark(s, row);
	else
		files_open_entry(s, row);
}

/* Whether FILE is one of FW89's own apps, which the image has a stub of. */
bool files_own_app(const char *file) {
	const struct fw89_app_def *def;
	size_t n = strcspn(file, ".");
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && strlen(def->id) == n && !strncmp(def->id, file, n))
			return true;
	return false;
}

static void open_installed(fw89_screen *s, const char *path) {
	struct fw89_store_package p;
	char name[48];
	snprintf(name, sizeof(name), "%.*s", (int)strcspn(fw89_path_name(path), "."), fw89_path_name(path));
	if (!fw89_store_package(name, &p) && p.app[0]) {
		char program[64];
		snprintf(program, sizeof(program), "/app/bin/%s.elf", p.app);
		files_open_file(s, program);
	} else {
		files_push_info(s, path);
	}
}

void files_open_file(fw89_screen *s, const char *p) {
	const char *name = fw89_path_name(p);
	if ((files_is_program(name) || files_is_library(name) || !strncmp(p, "/app/bin/", 9)) && fw89_module_kind(p) > 0) {
		/* An FW89 program (D111): a console one runs in the terminal, an app on its own. */
		char why[160] = "";
		int kind = fw89_module_kind(p);
		if (kind == FW89_MODULE_CONSOLE) {
			char arg[FOP_PATH_MAX + 8];
			snprintf(arg, sizeof(arg), "run:%s", p);
			fw89_app_start("terminal", arg);
		} else if (kind == FW89_MODULE_UI && strncmp(p, "/app/", 5) && files_own_app(name)) {
			files_run_package(s, p);
		} else if (kind == FW89_MODULE_UI) {
			if (fw89_app_start_file(p, NULL, why, sizeof(why)) < 0)
				fw89_error(why);
		} else {
			fw89_toast(fw89_tr("files.library"), FW89_ICON_INFO);
		}
	} else if (!strcasecmp(fw89_path_ext(name), "pkg89")) {
		/* One in /app/packages is installed: its app or program, or the details of a library. */
		if (fw89_path_within(p, "/app"))
			open_installed(s, p);
		else
			files_open_package(s, p);
	} else if (!strcasecmp(fw89_path_ext(name), "upd89")) {
		files_ask_update(s, p);
	} else if (!strcasecmp(fw89_path_ext(name), "ttf")) {
		char arg[FOP_PATH_MAX + 6];
		snprintf(arg, sizeof(arg), "font:%s", p);
		fw89_app_start("settings", arg);
	} else if (!strcasecmp(fw89_path_ext(name), "7cscheme") ||
	           !strcasecmp(fw89_path_ext(name), "7cicons")) {
		/* Settings asks to install the colour scheme or the icon pack. */
		char arg[FOP_PATH_MAX + 8];
		snprintf(arg, sizeof(arg), "%s:%s",
		        strcasecmp(fw89_path_ext(name), "7cicons") ? "theme" : "icons", p);
		fw89_app_start("settings", arg);
	} else if (!files_own_app("j2me") && (!strcasecmp(fw89_path_ext(name), "jad") || files_is_jar(name))) {
		fw89_error(fw89_tr("files.no_java"));
	} else if (!strcasecmp(fw89_path_ext(name), "jad")) {
		/* Java runs the jar it names; Back from its screen returns here. */
		fw89_app_start("j2me", p);
	} else if (files_is_jar(name)) {
		/* It runs in Java, with the .jad beside it; Back from its screen returns here. */
		if (files_jar_runs_here(p))
			fw89_app_start("j2me", p);
		else
			files_ask_install(s, p);
	} else {
		/* Back from the app that shows it returns here. */
		int r = fw89_open_file(p);
		if (r == -ENOTSUP) /* an .elf or .so that isn't FW89's */
			fw89_app_start("viewer", p);
		else if (r < 0 && fw89_file_kind(name) == FW89_FILE_AUDIO)
			fw89_error(fw89_tr("files.cant_play"));
	}
}

static const char *folder_where(fw89_screen *s) {
	return folder_title(folder_of(s));
}

static void folder_destroy(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	struct files *f = files_of(s);
	files_screen_gone(s);
	for (struct files_folder **p = &f->folders; *p; p = &(*p)->next) {
		if (*p == d) {
			*p = d->next;
			break;
		}
	}
	free_entries(d);
	free(d);
}

const struct fw89_screen_def files_folder_def = {.id = "folder",
        .build = folder_build,
        .key = folder_key,
        .activate = folder_activate,
        .destroy = folder_destroy,
        .where = folder_where};

void files_push_folder(fw89_app *app, const char *path) {
	struct files *f = fw89_app_data(app);
	struct files_folder *d = calloc(1, sizeof(*d));
	if (!d)
		return;
	snprintf(d->path, sizeof(d->path), "%s", path);
	d->stale = true;
	d->screen = fw89_screen_push(app, &files_folder_def, d);
	if (!d->screen) {
		free(d);
		return;
	}
	d->next = f->folders;
	f->folders = d;
}
