/* SPDX-License-Identifier: MIT */
/* The folder screens (doc/ui/README.md, "folder", "folder-empty", "no-card"). */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/system/program.h>

#include "install.h"
#include <fw89/system/drive_strip.h>
#include <fw89/system/attributes.h>
#include <fw89/system/usb.h>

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
	int r = fw89_name_compare(label(a), label(b));
	return r ? r : strcmp(a->name, b->name);
}

static int compare(const void *pa, const void *pb, int sort, bool reverse) {
	const struct files_entry *a = pa, *b = pb;
	if (a->dir != b->dir)
		return a->dir ? -1 : 1;
	int r = 0;
	if (!a->dir) {
		if (sort == EXTENSION)
			r = strcasecmp(fw89_path_extension(a->name), fw89_path_extension(b->name));
		if (sort >= SIZE && a->unknown != b->unknown)
			return a->unknown ? 1 : -1;
		if (sort == SIZE)
			r = (a->size > b->size) - (a->size < b->size);
		if (sort == MODIFIED)
			r = (a->modified > b->modified) - (a->modified < b->modified);
	}
	if (!r)
		r = by_name(a, b);
	return reverse ? (r > 0 ? -1 : r < 0) : r;
}
#define ORDER(fn, key, rev)                       \
	static int fn(const void *a, const void *b) { \
		return compare(a, b, key, rev);           \
	}
ORDER(reverse_name, NAME, true)
ORDER(by_extension, EXTENSION, false)
ORDER(reverse_extension, EXTENSION, true)
ORDER(by_size, SIZE, false)
ORDER(reverse_size, SIZE, true)
ORDER(by_date, MODIFIED, false)
ORDER(reverse_date, MODIFIED, true)

void files_sort(struct files_folder *d) {
	static int (*const cmp[][2])(const void *, const void *) = {{by_name, reverse_name},
	        {by_extension, reverse_extension}, {by_size, reverse_size}, {by_date, reverse_date}};
	if (d->n > 1)
		qsort(d->e, d->n, sizeof(*d->e), cmp[d->panel->sort][d->panel->reverse]);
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

/* path, a file "NAME.~fw" whose NAME is missing, is the new file of a replacement that a power cut
   interrupted (fs.h). Returns NAME's path, the caller's to free, or NULL. */
static char *interrupted(const char *path) {
	static const char end[] = ".~fw";
	size_t n = strlen(path) - strlen(end);
	struct stat st;
	if (strcmp(path + n, end) || path[n - 1] == '/')
		return NULL;
	char *name = strndup(path, n);
	if (name && (!lstat(name, &st) || errno != ENOENT)) {
		free(name);
		name = NULL;
	}
	return name;
}

/*
 * The names and kinds from the directory alone: a stat() per entry searches the FAT directory
 * from its start each time, seconds for a few hundred long names on the S75's card
 * (doc/ui/README.md, "Opening a song"). Sizes are read for the rows shown.
 * With finish, 1 when that finished an interrupted replacement: the folder is to be read again.
 */
static int read_folder(struct files_folder *d, bool finish) {
	char p[FOP_PATH_MAX], *left[8];
	unsigned cap = 0, nleft = 0;
	bool finished = false;
	DIR *dir = opendir(d->path);
	if (!dir)
		return -errno;
	finish = finish && !files_drive_readonly(files_drive_of(d->path));
	d->cut = 0;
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
		if (finish && S_ISREG(st.st_mode) && nleft < sizeof(left) / sizeof(left[0]) &&
		        ((left[nleft] = interrupted(p)) || (left[nleft] = files_tags_interrupted(p))))
			nleft++;
		unsigned hide = files_of(d->screen)->prefs.hidden;
		if (hide) {
			if ((hide & FW89_ATTR_HIDDEN) && de->d_name[0] == '.')
				continue;
			if (files_drive_of(d->path) == DRIVE_CARD) {
				unsigned mask;
				int attr = fw89_attributes(p, &mask);
				if (attr >= 0 && (attr & hide))
					continue;
			}
		}
		if (!S_ISDIR(st.st_mode) && d->panel->mask[0] && !files_match(d->panel->mask, de->d_name))
			continue;
		if (d->n == cap) {
			cap = cap ? cap * 2 : 32;
			struct files_entry *ne = realloc(d->e, cap * sizeof(*ne));
			if (!ne) {
				d->cut = -ENOMEM;
				break;
			}
			d->e = ne;
		}
		struct files_entry *e = &d->e[d->n];
		if (!(e->name = strdup(de->d_name))) {
			d->cut = -ENOMEM;
			break;
		}
		e->dir = S_ISDIR(st.st_mode);
		e->sized = e->dir || !known;
		e->unknown = false;
		e->size = e->dir ? 0 : (uint64_t)st.st_size;
		e->modified = st.st_mtime;
		e->items = -1;
		e->more = false;
		e->icon = 0;
		e->package = NULL;
		e->marked = false;
		d->n++;
	}
	if (!de && errno)
		d->cut = -errno;
	if (d->cut)
		printf("files: reading %s failed %d\n", d->path, d->cut);
	closedir(dir);
	while (nleft) {
		char *name = left[--nleft];
		int fd = fw89_file_open_read(name);
		if (fd >= 0)
			close(fd);
		finished |= fd >= 0 || files_tags_put_back(name);
		free(name);
	}
	return finished;
}

/* A list that isn't whole says so, once. */
static void cut_short(void *ctx) {
	struct files *f = ctx;
	struct files_folder *d = f->folders;
	char buf[32];
	if (d && f->front == d->screen && d->cut && files_drive_ready(files_drive_of(d->path)))
		fw89_error_show(files_error_text(buf, sizeof(buf), d->cut, files_drive_of(d->path)));
}

static int load(struct files_folder *d) {
	unsigned was_n = 0;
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
	d->sorted = false;
	d->stale = false;
	int cut = d->cut, r = read_folder(d, true);
	if (r > 0) {
		free_list(d->e, d->n);
		d->e = NULL;
		d->n = 0;
		r = read_folder(d, false);
	}
	d->err = r;
	if (r) {
		printf("files: open %s failed %d\n", d->path, r);
		free_list(was, was_n);
		free_entries(d);
		return r;
	}
	if (d->cut && d->cut != cut) {
		struct files *f = files_of(d->screen);
		fw89_timer_start_once(f->app, 1, cut_short, f);
	}
	if (!strcmp(d->path, FILES_PACKAGES))
		find_packages(d);
	files_sort(d);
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
	if (f->other)
		f->other->stale = true;
	for (struct files_folder *d = f->folders; d; d = d->next) {
		d->pending = 0;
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
	return fw89_screen_data(s);
}

static void folder_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char sub[48];
	struct files_folder *d = folder_of(s);
	struct files_entry *e = &d->e[i];
	if (!e->icon) {
		/* A Siemens melody and a subtitle can both end in .srt. Probe visible rows once. */
		char path[FOP_PATH_MAX];
		const char *name = e->name;
		if (!e->dir && !strcasecmp(fw89_path_extension(name), "srt") &&
		        snprintf(path, sizeof(path), "%s/%s", d->path, name) < (int)sizeof(path))
			name = path;
		e->icon = files_icon(name, e->dir);
	}
	r->icon = e->marked ? FW89_ICON_CHECK_CIRCLE | FW89_ICON_FILL : e->icon;
	r->label = label(e);
	r->label_scrolls = true;
	r->accent_icon = e->dir || e->marked;
	if (d->panel->view == COMPACT)
		return;
	if (e->package) {
		const struct fw89_store_package *p = e->package;
		char size[24];
		if (!e->marked) {
			if (p->icon != FW89_ICON_NONE)
				r->icon = p->icon;
			else if (!p->app[0])
				r->icon = FW89_ICON_CARDS;
			r->app_id = p->app[0] ? p->app : NULL;
		}
		snprintf(sub, sizeof(sub), "%s%s%s", p->version, p->version[0] ? " · " : "",
		        files_entry_size(d, e, size, sizeof(size)));
		r->second_line = sub;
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
			r->second_line = files_subst(sub, sizeof(sub), "files.items_over", "n", many);
		} else {
			r->second_line = fw89_trn("files.items", e->items, sub, sizeof(sub));
		}
	} else {
		r->second_line = files_entry_size(d, e, sub, sizeof(sub));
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
	return fw89_path_file_name(d->path);
}

unsigned files_focus(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	return d->gallery ? d->at : fw89_list_focused_row(s);
}
void files_go(fw89_screen *s, unsigned i) {
	struct files_folder *d = folder_of(s);
	if (i >= d->n)
		return;
	if (d->gallery)
		files_grid_focus(s, i);
	else
		fw89_list_set_focused_row(s, i);
}
static void remember(struct files_folder *d) {
	unsigned i = files_focus(d->screen);
	if (i < d->n)
		snprintf(d->panel->name, sizeof(d->panel->name), "%s", d->e[i].name);
}
void files_navigate(fw89_screen *s, const char *path, const char *name) {
	struct files_folder *d = folder_of(s);
	char next[FOP_PATH_MAX];
	snprintf(next, sizeof(next), "%s", path);
	snprintf(d->focus_name, sizeof(d->focus_name), "%s", name ? name : "");
	files_grid_cancel(d);
	free_entries(d);
	strcpy(d->path, next);
	d->cut = 0;
	d->stale = d->reset = true;
	d->pending = 0;
	fw89_screen_rebuild(s);
}
void files_switch(fw89_screen *s) {
	struct files *f = files_of(s);
	struct files_folder *d = folder_of(s);
	unsigned other = 1 - f->prefs.active;
	struct panel *panel = &f->prefs.panels[other];
	if (!f->other) {
		f->other = calloc(1, sizeof(*d));
		if (!f->other)
			return;
		f->other->panel = panel;
		f->other->stale = true;
		snprintf(f->other->path, sizeof(d->path), "%s", panel->path[0] ? panel->path : d->path);
		snprintf(f->other->focus_name, 256, "%s", panel->name);
	}
	remember(d);
	snprintf(d->focus_name, 256, "%s", d->panel->name);
	files_grid_cancel(d);
	struct grid *grid = d->grid;
	d->grid = NULL;
	struct files_folder *next = d->next;
	struct files_folder swap = *d;
	*d = *f->other;
	*f->other = swap;
	f->other->screen = NULL;
	f->other->next = NULL;
	d->grid = grid;
	d->next = next;
	d->screen = s;
	d->pending = 0;
	d->reset = true;
	f->prefs.active = other;
	fw89_screen_rebuild(s);
}

static void drive_indicators(fw89_screen *s, struct files_folder *d) {
	int current = files_drive_of(d->path);
	if (current == DRIVE_NONE)
		return;
	struct files *f = files_of(s);
	if (!f->available) {
		int drives[DRIVE_COUNT];
		unsigned n = files_drives(drives);
		for (unsigned i = 0; i < n; i++)
			f->available |= 1u << drives[i];
	}
	unsigned mask = (f->available & ~f->prefs.drives) | (1u << current);
	fw89_title_drives(s, mask, current);
}
static void store_free(void *ctx) {
	struct files *f = ctx;
	if (fw89_store_running())
		return;
	fw89_timer_stop(f->store_wait);
	f->store_wait = 0;
	files_refresh(f);
}

static void folder_build(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	char buf[96];
	files_front(s);
	struct files *f = files_of(s);
	d->screen = s;
	files_tags_front(s);
	d->panel = &f->prefs.panels[f->prefs.active];
	snprintf(d->panel->path, sizeof(d->panel->path), "%s", d->path);
	if (f->prefs.full)
		fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_FULL_SCREEN);
	if (f->other || d->panel->mask[0]) {
		snprintf(buf, sizeof(buf), "%u %s%s%s", 1 + f->prefs.active, d->panel->mask,
		        d->panel->mask[0] ? " · " : "", folder_title(d));
		fw89_title_data(s, buf);
	} else
		fw89_title_data(s, folder_title(d));
	unsigned at = d->reset ? 0 : files_focus(s);
	if (d->panel->view != GALLERY || !d->n || d->stale)
		drive_indicators(s, d);
	d->reset = false;
	if (d->stale) {
		files_grid_cancel(d);
		if (!d->focus_name[0] && at < d->n)
			snprintf(d->focus_name, 256, "%s", d->e[at].name);
	}
	if (!files_drive_ready(files_drive_of(d->path))) {
		free_entries(d);
		d->stale = true;
		bool pc = fw89_usb_has_card();
		fw89_screen_set_empty_message(s, FW89_ICON_SIM_CARD, fw89_tr(pc ? "usb.card" : "files.no_card"),
		        fw89_tr(pc ? "usb.card_hint" : "files.no_card_hint"));
		fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	const bool job = !strcmp(d->path, FILES_PACKAGES) && fw89_store_running();
	if (job && f->store_wait <= 0)
		f->store_wait = fw89_timer_start_repeating(f->app, 300, store_free, f);
	if (job && d->stale && !d->n) {
		fw89_screen_set_empty_message(s, FW89_ICON_SQUARES_FOUR, fw89_tr("store.busy"), NULL);
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (d->stale && !job)
		load(d);
	if (d->err) {
		fw89_screen_set_empty_message(s, FW89_ICON_FOLDER_OPEN, fw89_tr("files.cant_open"),
		        files_error_text(buf, sizeof(buf), d->err, files_drive_of(d->path)));
		fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (!d->n) {
		d->selecting = false;
		bool filtered = d->panel->mask[0];
		fw89_screen_set_empty_message(s, FW89_ICON_FOLDER_OPEN,
		        fw89_tr(filtered ? "files.filter_none" : "files.folder_empty"),
		        filtered ? d->panel->mask : fw89_tr("files.folder_empty_hint"));
		const char *options = fw89_tr("ui.options");
		fw89_screen_set_softkeys(s, options, FW89_ICON_NONE, fw89_tr("ui.back"));
		return;
	}
	if (at >= d->n)
		at = d->n - 1;
	if (d->focus_name[0]) {
		for (unsigned i = 0; i < d->n; i++)
			if (!strcmp(d->e[i].name, d->focus_name))
				at = i;
		d->focus_name[0] = '\0';
	}
	d->at = at;
	files_metadata(d);
	d->gallery = d->panel->view == GALLERY && files_grid(s);
	if (d->panel->view == GALLERY) {
		if (!d->gallery || d->at < 9)
			drive_indicators(s, d);
		else
			fw89_title_drives(s, 0, 0);
	}
	if (!d->gallery) {
		fw89_screen_set_list(s, d->n, d->panel->view == COMPACT ? FW89_ROW_SINGLE : FW89_ROW_DOUBLE,
		        folder_row, at);
		if (fw89_list_focused_row(s) != at)
			fw89_list_set_focused_row(s, at);
	}
	if (d->selecting)
		fw89_screen_set_title(s, files_marked_title(d, buf, sizeof(buf)));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), d->selecting ? FW89_ICON_CHECK_CIRCLE : FW89_ICON_CHECK,
	        fw89_tr(d->selecting ? "ui.done" : "ui.back"));
}

static bool folder_key(fw89_screen *s, const struct fw89_key *k) {
	if (files_busy(files_of(s)))
		return true;
	struct files_folder *d = folder_of(s);
	if (k->type == FW89_KEY_PRESS && k->role == FW89_KEY_ROLE_SOFT_RIGHT) {
		d->pending = 0;
		if (d->selecting) {
			files_select_end(s);
			return true;
		}
		if (!d->external && strcmp(d->path, FILES_PACKAGES) &&
		        strcmp(d->path, files_drive_root(files_drive_of(d->path)))) {
			char parent[FOP_PATH_MAX];
			snprintf(parent, sizeof(parent), "%.*s", (int)fw89_path_parent_length(d->path), d->path);
			files_navigate(s, parent, fw89_path_file_name(d->path));
			return true;
		}
	}
	if (k->type == FW89_KEY_PRESS && k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		d->pending = 0;
		files_options(s);
		return true;
	}
	if (d->gallery && d->n && (k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT)) {
		int step = k->role == FW89_KEY_ROLE_LEFT    ? -1
		           : k->role == FW89_KEY_ROLE_RIGHT ? 1
		           : k->role == FW89_KEY_ROLE_UP    ? -3
		           : k->role == FW89_KEY_ROLE_DOWN  ? 3
		                                        : 0;
		if (step) {
			int pos = (int)d->at + step;
			files_go(s, pos < 0 ? 0 : pos >= (int)d->n ? d->n - 1 : (unsigned)pos);
			return true;
		}
		if (k->role == FW89_KEY_ROLE_CENTER) {
			if (k->type == FW89_KEY_PRESS) {
				if (d->selecting)
					files_mark(s, d->at);
				else
					files_open_entry(s, d->at);
			}
			return true;
		}
	}
	return files_shortcut(s, k);
}

void files_open_entry(fw89_screen *s, unsigned row) {
	struct files_folder *d = folder_of(s);
	char p[FOP_PATH_MAX];
	if (row >= d->n)
		return;
	struct files_entry *e = &d->e[row];
	if (snprintf(p, sizeof(p), "%s/%s", d->path, e->name) >= (int)sizeof(p))
		return;
	if (e->dir && !d->external)
		files_navigate(s, p, NULL);
	else if (e->dir)
		files_push_folder(fw89_screen_app(s), p);
	else {
		if (fw89_file_get_kind(p) == FW89_FILE_VIDEO)
			files_grid_stop(d);
		files_open_file(s, p);
	}
}

static void folder_activate(fw89_screen *s, unsigned row) {
	if (folder_of(s)->selecting)
		files_mark(s, row);
	else
		files_open_entry(s, row);
}

/* Whether FILE is one of FW89's own apps, which the image has a stub of. */
bool files_own_app(const char *file) {
	const struct fw89_app_definition *def;
	size_t n = strcspn(file, ".");
	for (unsigned i = 0; (def = fw89_app_at(i)) != NULL; i++)
		if (def->id && strlen(def->id) == n && !strncmp(def->id, file, n))
			return true;
	return false;
}

static void open_installed(fw89_screen *s, const char *path) {
	struct fw89_store_package p;
	char name[48];
	snprintf(name, sizeof(name), "%.*s", (int)strcspn(fw89_path_file_name(path), "."),
	        fw89_path_file_name(path));
	if (!fw89_store_package(name, &p) && p.app[0]) {
		char program[64];
		snprintf(program, sizeof(program), "/app/bin/%s.elf", p.app);
		files_open_file(s, program);
	} else {
		files_push_info(s, path);
	}
}

void files_open_file(fw89_screen *s, const char *p) {
	const char *name = fw89_path_file_name(p);
	if ((files_is_program(name) || files_is_library(name) || !strncmp(p, "/app/bin/", 9)) &&
	        fw89_program_get_kind(p) > 0) {
		/* An FW89 program (D111): a console one runs in the terminal, an app on its own. */
		char why[FW89_STORE_TEXT_SIZE] = "";
		int kind = fw89_program_get_kind(p);
		if (kind == FW89_MODULE_CONSOLE) {
			char arg[FOP_PATH_MAX + 8];
			snprintf(arg, sizeof(arg), "run:%s", p);
			fw89_app_start("terminal", arg);
		} else if (kind == FW89_MODULE_UI && strncmp(p, "/app/", 5) && files_own_app(name)) {
			files_run_package(s, p);
		} else if (kind == FW89_MODULE_UI) {
			if (fw89_app_start_from_file(p, NULL, why, sizeof(why)) < 0)
				fw89_error_show(why);
		} else {
			fw89_toast_show(fw89_tr("files.library"), FW89_ICON_INFO);
		}
	} else if (!strcasecmp(fw89_path_extension(name), "zip")) {
		struct files_folder *other = files_of(s)->other;
		char arg[2 * FOP_PATH_MAX + 8];
		const char *dest = other && !other->err ? other->path : "";
		snprintf(arg, sizeof(arg), "browse:%s%s%s", p, *dest ? "\n" : "", dest);
		if (fw89_app_start("archives", arg) < 0)
			fw89_file_open_in_app(p);
	} else if (!strcasecmp(fw89_path_extension(name), "pkg89")) {
		/* One in /app/packages is installed: its app or program, or the details of a library. */
		if (fw89_path_is_within(p, "/app"))
			open_installed(s, p);
		else
			files_open_package(s, p);
	} else if (!strcasecmp(fw89_path_extension(name), "upd89")) {
		files_ask_update(s, p);
	} else if (!strcasecmp(fw89_path_extension(name), "ttf")) {
		char arg[FOP_PATH_MAX + 6];
		snprintf(arg, sizeof(arg), "font:%s", p);
		fw89_app_start("settings", arg);
	} else if (!strcasecmp(fw89_path_extension(name), "7cscheme") ||
	           !strcasecmp(fw89_path_extension(name), "7cicons")) {
		/* Settings asks to install the colour scheme or the icon pack. */
		char arg[FOP_PATH_MAX + 8];
		snprintf(arg, sizeof(arg), "%s:%s",
		        strcasecmp(fw89_path_extension(name), "7cicons") ? "theme" : "icons", p);
		fw89_app_start("settings", arg);
	} else if (!files_own_app("j2me") &&
	           (!strcasecmp(fw89_path_extension(name), "jad") || files_is_jar(name))) {
		fw89_error_show(fw89_tr("files.no_java"));
	} else if (!strcasecmp(fw89_path_extension(name), "jad")) {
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
		int r = fw89_file_open_in_app(p);
		if (r == -ENOTSUP) /* an .elf or .so that isn't FW89's */
			fw89_app_start("viewer", p);
		else if (r == -EAGAIN)
			fw89_toast_show(fw89_tr("ui.sound_busy"), FW89_ICON_MUSIC_NOTES);
		else if (r < 0 && fw89_file_get_kind(name) == FW89_FILE_AUDIO)
			fw89_error_show(fw89_tr("files.cant_play"));
	}
}

static const char *folder_where(fw89_screen *s) {
	return folder_title(folder_of(s));
}

static void folder_destroy(fw89_screen *s) {
	struct files_folder *d = folder_of(s);
	struct files *f = files_of(s);
	if (d == f->folders)
		remember(d);
	files_screen_gone(s);
	for (struct files_folder **p = &f->folders; *p; p = &(*p)->next) {
		if (*p == d) {
			*p = d->next;
			break;
		}
	}
	files_release(d);
}
void files_release(struct files_folder *d) {
	if (!d)
		return;
	files_grid_stop(d);
	free_entries(d);
	files_edit_free(d->edit);
	free(d->tags);
	free(d);
}

const struct fw89_screen_definition files_folder_def = {.id = "folder",
        .build = folder_build,
        .key = folder_key,
        .row_chosen = folder_activate,
        .destroy = folder_destroy,
        .switcher_subtitle = folder_where};

void files_push_folder(fw89_app *app, const char *path) {
	struct files *f = fw89_app_data(app);
	struct files_folder *d = calloc(1, sizeof(*d));
	if (!d)
		return;
	d->panel = &f->prefs.panels[f->prefs.active];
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
