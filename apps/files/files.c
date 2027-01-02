/* SPDX-License-Identifier: MIT */
/* The Files app: its lifecycle, card events, drives, paths and texts (files.h). */
#include <fw89/system/app.h>
#include <fw89/system/bus.h>
#include <fw89/system/fs.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <fw89/system/jars.h>
#include <fw89/system/store.h>
#include <fw89/system/usb.h>

#include "install.h"

struct files *files_of(fw89_screen *s) {
	return fw89_app_data(fw89_screen_app(s));
}

void files_front(fw89_screen *s) {
	files_of(s)->front = s;
}

void files_screen_gone(fw89_screen *s) {
	struct files *f = files_of(s);
	if (f && f->front == s)
		f->front = NULL;
}

/* --- Drives and paths ----------------------------------------------------------------------- */

static const char *const roots[DRIVE_COUNT] = {[DRIVE_PHONE] = FW89_FOLDER_PHONE,
        [DRIVE_CACHE] = FW89_FOLDER_CACHE,
        [DRIVE_CONFIG] = FW89_FOLDER_CONFIG,
        [DRIVE_APPS] = "/app",
        [DRIVE_CARD] = FW89_FOLDER_CARD};
static const char *const names[DRIVE_COUNT] = {[DRIVE_PHONE] = "files.phone",
        [DRIVE_CACHE] = "files.cache",
        [DRIVE_CONFIG] = "files.config",
        [DRIVE_APPS] = "files.apps",
        [DRIVE_CARD] = "files.card"};

int files_drive_of(const char *path) {
	for (int d = 0; d < DRIVE_COUNT; d++)
		if (fw89_path_is_within(path, roots[d]))
			return d;
	return DRIVE_NONE;
}

const char *files_drive_root(int drive) {
	return drive > DRIVE_NONE && drive < DRIVE_COUNT ? roots[drive] : FW89_FOLDER_PHONE;
}

const char *files_drive_name(int drive) {
	return fw89_tr(names[drive > DRIVE_NONE && drive < DRIVE_COUNT ? drive : DRIVE_PHONE]);
}

bool files_drive_ready(int drive) {
	if (drive == DRIVE_APPS)
		return fw89_store_available() || fw89_store_count() > 0;
	if (drive == DRIVE_CACHE || drive == DRIVE_CONFIG) {
		struct stat st;
		return stat(roots[drive], &st) == 0 && S_ISDIR(st.st_mode);
	}
	if (drive != DRIVE_CARD)
		return true;
	struct fw89_status st;
	fw89_status_get(&st);
	return st.card == FW89_CARD_MOUNTED;
}

bool files_drive_readonly(int drive) {
	struct stat st;
	if (drive == DRIVE_APPS)
		return true;
	if (drive != DRIVE_CACHE && drive != DRIVE_CONFIG)
		return false;
	return stat(roots[drive], &st) == 0 && !(st.st_mode & S_IWUSR);
}

unsigned files_drives(int out[DRIVE_COUNT]) {
	unsigned n = 0;
	for (int d = 0; d < DRIVE_COUNT; d++)
		if (d == DRIVE_CARD ? fw89_device_has_card_slot() : files_drive_ready(d))
			out[n++] = d;
	return n;
}

void files_display_path(char *buf, size_t len, const char *path) {
	int d = files_drive_of(path);
	if (d == DRIVE_NONE) {
		snprintf(buf, len, "%s", path);
		return;
	}
	snprintf(buf, len, "%s%s", files_drive_name(d), path + strlen(files_drive_root(d)));
}

size_t files_name_max(int drive) {
	return drive == DRIVE_PHONE || drive == DRIVE_CACHE || drive == DRIVE_CONFIG
	               ? FW89_FILE_NAME_MAX_UTF16_UNITS
	               : 255;
}

bool files_space(int drive, uint64_t *avail, uint64_t *total, uint64_t *bsize) {
	return files_drive_ready(drive) && fw89_fs_space(files_drive_root(drive), avail, total, bsize);
}

const char *files_subst(
        char *buf, size_t len, const char *key, const char *name, const char *value) {
	char k[24];
	const char *t = fw89_tr(key);
	snprintf(k, sizeof(k), "{%s}", name);
	const char *at = strstr(t, k);
	if (!at)
		snprintf(buf, len, "%s", t);
	else
		snprintf(buf, len, "%.*s%s%s", (int)(at - t), t, value, at + strlen(k));
	return buf;
}

void files_free_text(char *buf, size_t len, uint64_t bytes) {
	char size[32];
	fw89_format_size(size, sizeof(size), bytes);
	files_subst(buf, len, fw89_theme_size(FW89_SIZE_SCREEN_W) < 200 ? "files.free_short" : "ui.free",
	        "size", size);
}

/* --- Errors --------------------------------------------------------------------------------- */

const char *files_error_text(char *buf, size_t len, int err, int drive) {
	char n[16];
	/* ENODEV: storaged took the card away before the UI heard of it. */
	if ((drive == DRIVE_CARD && !files_drive_ready(DRIVE_CARD)) || err == -ENODEV)
		return fw89_tr(fw89_usb_has_card() ? "usb.card" : "files.err_removed");
	switch (err) {
		case -ENOSPC:
			return fw89_tr(drive == DRIVE_CARD ? "files.err_card_full" : "files.err_phone_full");
		case -EACCES:
			return fw89_tr("files.err_protected");
		case -EBUSY:
			return fw89_tr("files.err_busy");
		case -EROFS:
			return fw89_tr(drive == DRIVE_CARD ? "files.err_readonly" : "files.read_only");
		case -ENOMEM:
			return fw89_tr("ui.no_memory");
		case -ENAMETOOLONG:
			return fw89_tr("files.err_path");
		case -EEXIST:
			return fw89_tr("files.name_taken");
		case -ENOENT:
			return fw89_tr("files.err_gone");
		case -EIO:
			return fw89_tr("files.err_io");
		case -EINVAL:
			return fw89_tr("files.name_bad");
		case -ELOOP:
			return fw89_tr("files.err_deep");
		default:
			snprintf(n, sizeof(n), "%d", -err);
			return files_subst(buf, len, "files.err_other", "n", n);
	}
}

void files_warn(fw89_screen *s, const char *title, const char *text) {
	struct fw89_dialog d = {.icon = FW89_ICON_WARNING,
	        .tone = FW89_DIALOG_WARNING,
	        .title = title,
	        .text = text,
	        .dismiss_label = fw89_tr("ui.ok")};
	char both[1000];
	if (!files_of(s)->away) {
		fw89_dialog_show(s, &d);
		return;
	}
	snprintf(both, sizeof(both), "%s\n%s", title, text);
	fw89_error_show(both);
}

void files_error(fw89_screen *s, const char *title_key, int err, int drive) {
	char buf[96];
	files_warn(s, fw89_tr(title_key), files_error_text(buf, sizeof(buf), err, drive));
}

/* --- File types ----------------------------------------------------------------------------- */

static bool ext_in(const char *name, const char *const *list, size_t n) {
	const char *e = fw89_path_extension(name);
	for (size_t i = 0; i < n; i++)
		if (!strcasecmp(e, list[i]))
			return true;
	return false;
}

bool files_is_jar(const char *name) {
	return !strcasecmp(fw89_path_extension(name), "jar");
}

bool files_is_program(const char *name) {
	return !strcasecmp(fw89_path_extension(name), "elf");
}

bool files_is_library(const char *name) {
	return !strcasecmp(fw89_path_extension(name), "so");
}

bool files_is_package(const char *name) {
	return files_is_program(name) || files_is_library(name) ||
	       !strcasecmp(fw89_path_extension(name), "pkg89") || !strcasecmp(fw89_path_extension(name), "zip");
}

bool files_jar_runs_here(const char *path) {
	return strlen(path) <= FW89_JAVA_PATH_MAX &&
	       strlen(fw89_path_file_name(path)) <= FW89_JAVA_NAME_MAX && !strchr(path, ';');
}

uint16_t files_icon(const char *name, bool dir) {
	static const char *const text[] = {"txt"};
	static const char *const list[] = {"m3u", "m3u8"};
	if (dir)
		return FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
	int kind = fw89_file_get_kind(name);
	if (kind == FW89_FILE_AUDIO)
		return FW89_ICON_FILE_AUDIO;
	if (ext_in(name, list, sizeof(list) / sizeof(list[0])))
		return FW89_ICON_PLAYLIST;
	if (files_is_jar(name))
		return FW89_ICON_CARDS;
	if (files_is_program(name))
		return FW89_ICON_CARET_RIGHT;
	if (files_is_library(name))
		return FW89_ICON_CARDS;
	if (!strcasecmp(fw89_path_extension(name), "pkg89"))
		return FW89_ICON_SQUARES_FOUR;
	if (!strcasecmp(fw89_path_extension(name), "upd89"))
		return FW89_ICON_DEVICE_MOBILE;
	if (!strcasecmp(fw89_path_extension(name), "ttf"))
		return FW89_ICON_FILE_TEXT;
	if (!strcasecmp(fw89_path_extension(name), "7cscheme") || !strcasecmp(fw89_path_extension(name), "7cicons"))
		return FW89_ICON_IMAGES;
	if (kind == FW89_FILE_DOCUMENT)
		return !strcasecmp(fw89_path_extension(name), "pdf") ? FW89_ICON_FILE_PDF : FW89_ICON_FILE_ZIP;
	if (kind == FW89_FILE_PICTURE)
		return FW89_ICON_FILE_IMAGE;
	if (kind == FW89_FILE_VIDEO)
		return FW89_ICON_PLAY;
	if (ext_in(name, text, sizeof(text) / sizeof(text[0])))
		return FW89_ICON_FILE_TEXT;
	return FW89_ICON_FILE;
}

/* --- The library ---------------------------------------------------------------------------- */

#define RESCAN_MS    2000
#define RESCAN_TRIES 15

static void rescan(void *ctx) {
	struct files *f = ctx;
	f->rescan = 0;
	/* mediad refuses while a scan runs: ask again later, so the last change is seen. */
	if (fw89_media_rescan() == -EBUSY && ++f->rescan_tries < RESCAN_TRIES)
		f->rescan = fw89_timer_start_once(f->app, RESCAN_MS, rescan, f);
}

void files_media_changed(struct files *f, const char *path) {
	jars_changed(path);
	if (!fw89_path_is_within(path, FW89_FOLDER_CARD) && !fw89_path_is_within(path, "/data/music") &&
	        !fw89_path_is_within("/data/music", path) && !fw89_path_is_within(path, "/data/Sounds") &&
	        !fw89_path_is_within("/data/Sounds", path))
		return;
	fw89_timer_stop(f->rescan);
	f->rescan = 0;
	f->rescan_tries = 0;
	rescan(f);
}

/* --- The app -------------------------------------------------------------------------------- */

static void on_event(const struct fw89_event *ev, void *ctx) {
	struct files *f = ctx;
	/* An external write (including an ADB push) triggers a library scan
	 * without a card change. Refresh a folder already open in Files. */
	if (ev->type == FW89_EVENT_MEDIA && ev->data.media.library_changed && !files_busy(f))
		files_refresh(f);
	if (ev->type != FW89_EVENT_CARD || ev->data.card.state == f->card)
		return;
	f->card = ev->data.card.state;
	files_card_changed(f);
}

static int files_create(fw89_app *app) {
	struct files *f = calloc(1, sizeof(*f));
	if (!f)
		return -ENOMEM;
	struct fw89_status st;
	fw89_status_get(&st);
	f->app = app;
	fop_begin = fw89_unfinished_begin;
	fop_end = fw89_unfinished_end;
	files_prefs_load(f);
	f->card = st.card;
	fw89_app_set_data(app, f);
	f->sub = fw89_event_subscribe(
	        app, FW89_EVENT_CARD | FW89_EVENT_MEDIA, on_event, f);
	if (!fw89_screen_push(app, &files_drives_def, NULL))
		return -ENOMEM;
	struct panel *v = f->prefs.panels + f->prefs.active;
	if (f->prefs.restore && v->path[0] && files_drive_ready(files_drive_of(v->path))) {
		struct stat st;
		while (*v->path && (stat(v->path, &st) || !S_ISDIR(st.st_mode)))
			v->path[fw89_path_parent_length(v->path)] = 0;
		if (v->path[0]) {
			files_push_folder(app, v->path);
			if (f->folders) {
				snprintf(f->folders->focus_name, 256, "%s", v->name);
				fw89_screen_rebuild(f->folders->screen);
			}
		}
	}
	return 0;
}

/* Another app shows PATH: a drive, or a file or folder, focused in the folder it is in.
   "tags:PATH" goes on to edit a song's tags, "send:PATH" to send the file over Bluetooth. */
static void files_open(fw89_app *app, const char *path) {
	struct files *f = fw89_app_data(app);
	char dir[FOP_PATH_MAX];
	bool tags = !strncmp(path, "tags:", 5), send = !strncmp(path, "send:", 5);
	if (tags || send)
		path += 5;
	int drive = files_drive_of(path);
	if (files_busy(f) || drive == DRIVE_NONE || !files_drive_ready(drive))
		return;
	bool root = !strcmp(path, files_drive_root(drive));
	snprintf(dir, sizeof(dir), "%.*s", (int)(root ? strlen(path) : fw89_path_parent_length(path)),
	        path);
	struct files_folder *before = f->folders;
	files_push_folder(app, dir);
	struct files_folder *d = f->folders;
	if (d != before)
		d->external = true;
	if (root || d == before)
		return;
	snprintf(d->focus_name, sizeof(d->focus_name), "%s", fw89_path_file_name(path));
	fw89_screen_rebuild(d->screen);
	if (tags)
		files_tags(d->screen, path, true);
	else if (send)
		files_send(d->screen, path);
}

static void files_resume(fw89_app *app) {
	struct files *f = fw89_app_data(app);
	struct fw89_status st;
	fw89_status_get(&st);
	f->away = false;
	f->card = st.card;
	if (f->other)
		f->other->stale = true;
	for (struct files_folder *d = f->folders; d; d = d->next)
		d->pending = 0;
	/* Other apps may have changed files meanwhile (a saved playlist). */
	for (struct files_folder *d = f->folders; d; d = d->next)
		d->stale = true;
}

/* Also when the phone switches off with Files in front. */
static void files_pause(fw89_app *app) {
	struct files *f = fw89_app_data(app);
	f->away = true;
	files_prefs_save(f);
}

static void files_destroy(fw89_app *app) {
	struct files *f = fw89_app_data(app);
	if (!f)
		return;
	/* Not joined: removing a partial copy can take long, and this is the UI thread. */
	if (f->op.op)
		fop_drop(f->op.op);
	fop_list_put(f->op.list);
	fop_list_put(f->dialog_list);
	jarinst_put(f->jars);
	files_prefs_save(f);
	for (unsigned i = 0; i < 2; i++)
		for (unsigned j = 0; j < DRIVE_COUNT; j++)
			free(f->location[i][j]);
	files_clip_free(f);
	free(f->archive_arg);
	files_release(f->other);
	free(f);
}

#ifdef FW89_DIAGNOSTICS
/* "fw89 files open PATH": opens PATH's folder and the file in it, as Centre on it would.
   "fw89 files option PATH KEY": in PATH's folder, the option KEY (a string key) on PATH. */
static int files_command(fw89_app *app, int argc, char *argv[]) {
	struct files *f = fw89_app_data(app);
	bool option = argc == 3 && !strcmp(argv[0], "option");
	if (!f || (!option && (argc != 2 || strcmp(argv[0], "open")))) {
		printf("files: FAIL usage: open PATH | option PATH KEY\n");
		return -1;
	}
	char dir[FOP_PATH_MAX];
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	char *slash = strrchr(dir, '/');
	if (!slash || slash == dir) {
		printf("files: FAIL not a file path\n");
		return -1;
	}
	*slash = 0;
	/* In front, so that the folder is built (listed) now, as the user would see it. */
	fw89_app_start("files", NULL);
	files_push_folder(app, dir);
	if (!f->front) {
		printf("files: FAIL no folder screen\n");
		return -1;
	}
	if (option) {
		struct files_folder *d = fw89_screen_data(f->front);
		unsigned i = 0;
		while (i < d->n && strcmp(d->e[i].name, slash + 1))
			i++;
		if (i == d->n) {
			printf("files: FAIL no %s\n", argv[1]);
			return -1;
		}
		files_go(f->front, i);
		if (files_option(f->front, argv[2])) {
			printf("files: FAIL no option %s\n", argv[2]);
			return -1;
		}
		printf("files: OK %s on %s\n", argv[2], argv[1]);
		return 0;
	}
	files_open_file(f->front, argv[1]);
	printf("files: OK opened %s\n", argv[1]);
	return 0;
}
#endif

const struct fw89_app_definition fw89_app_files = {
        .id = "files",
        .name = "files.name",
        .status_line = "files.status",
        .icon = FW89_ICON_FOLDER_SIMPLE,
        .create = files_create,
        .pause = files_pause,
        .resume = files_resume,
        .open = files_open,
        .destroy = files_destroy,
#ifdef FW89_DIAGNOSTICS
        .console_command = files_command,
#endif
};
