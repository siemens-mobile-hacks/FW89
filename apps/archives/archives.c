/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <fw89/fw89.h>
#include "archivejob.h"

#define SHOW_AFTER_MS 1000 /* the progress dialog, only for slow extractions */

struct archives {
	fw89_screen *screen, *over;
	fw89_timer *timer;
	struct archive_job *job;
	bool busy;
	enum archive_action action;
	int err, index;
	char path[512], dest[512], at[512];
	char *entries; /* what a new archive of several entries is made from (fw89_archive_zip) */
	char **dirs;
	unsigned ndirs;
	struct member *members;
	unsigned count, focus;
	uint64_t total;   /* the bytes an extraction writes; 0 unknown */
	uint32_t started; /* when it began */
	bool progress;    /* its dialog is up */
};

static void start(struct archives *d, enum archive_action action);

static void retry(fw89_screen *s, bool left);
static const char *failure(struct archives *d) {
	switch (d->err) {
		case -EACCES:
		case -EROFS:
			return fw89_tr("documents.readonly");
		case -ENOSPC:
			return fw89_tr(fw89_path_within(d->at, FW89_DIR_CARD) ? "files.err_card_full"
			                                                      : "files.err_phone_full");
		case -ENAMETOOLONG:
			return fw89_tr("documents.long");
		case -EEXIST:
			return fw89_tr("files.name_taken");
		case -EINVAL:
			return fw89_tr("documents.error");
		case -ENOTSUP:
			return fw89_tr("documents.password");
		case -EFBIG:
			return fw89_tr("documents.too_large");
		default:
			return fw89_tr("files.err_io");
	}
}
static void hide_progress(struct archives *d) {
	if (d->progress)
		fw89_progress_close(d->screen);
	d->progress = false;
}
/* The job's thread removes what it extracted. The progress dialog is closed already. */
static void cancelled(fw89_screen *s) {
	struct archives *d = fw89_screen_ctx(s);
	d->progress = false;
	if (!d->busy || d->action != ARCHIVE_EXTRACT)
		return;
	archive_job_drop(d->job);
	d->job = NULL;
	d->busy = false;
	fw89_screen_rebuild(s);
	fw89_toast(fw89_tr("files.stopped"), FW89_ICON_X);
}
static void show_progress(struct archives *d) {
	if (!d->progress) {
		if (fw89_ms() - d->started < SHOW_AFTER_MS)
			return;
		d->progress = true;
		fw89_progress_show(
		        d->screen, FW89_ICON_FOLDER_OPEN, fw89_tr("documents.extracting"), cancelled);
	}
	char item[256], done[24], total[24], bytes[56];
	uint64_t n;
	archive_job_progress(d->job, item, sizeof(item), &n);
	fw89_format_size(done, sizeof(done), n);
	fw89_format_size(total, sizeof(total), d->total);
	snprintf(bytes, sizeof(bytes), d->total ? "%s / %s" : "%s", done, total);
	fw89_progress_update(d->screen, *item ? item : "…", NULL,
	        d->total ? (unsigned)(n < d->total ? n * 100 / d->total : 100) : 0, bytes);
}
/* As the list gives them: an entry with a directory's name takes what is in it along. */
static uint64_t bytes_of(const struct archives *d) {
	uint64_t sum = 0;
	const struct member *of = d->index < 0 ? NULL : &d->members[d->index];
	size_t n = of ? strlen(of->name) : 0;
	n -= n && of->name[n - 1] == '/';
	for (unsigned i = 0; i < d->count; i++) {
		const struct member *m = &d->members[i];
		if (of && m != of && (of->size != -2 || strncmp(m->name, of->name, n) || m->name[n] != '/'))
			continue;
		if (m->size == -1)
			return 0;
		sum += m->size > 0 ? (uint64_t)m->size : 0;
	}
	return sum;
}
static void poll_job(void *ctx) {
	struct archives *d = ctx;
	if (!d->busy)
		return;
	if (!archive_job_done(d->job)) {
		if (d->action == ARCHIVE_EXTRACT)
			show_progress(d);
		return;
	}
	struct archive_result r;
	archive_job_finish(d->job, &r);
	d->job = NULL;
	d->err = r.err;
	strcpy(d->dest, r.dest);
	if (d->action == ARCHIVE_LIST) {
		d->members = r.members;
		d->count = r.count;
	}
	d->busy = false;
	if (d->action == ARCHIVE_PACK && !d->err) {
		if (!d->entries)
			strcat(d->path, ".zip");
		start(d, ARCHIVE_LIST);
		return;
	}
	if (d->action == ARCHIVE_EXTRACT) {
		hide_progress(d);
		bool failed = d->err != 0;
		const char *reason = failed ? failure(d) : NULL;
		d->err = 0;
		fw89_screen_rebuild(d->screen);
		fw89_dialog_show(d->screen,
		        &(struct fw89_dialog){
		                .title = fw89_tr(failed ? "documents.failed" : "documents.saved"),
		                .name = fw89_path_name(d->dest),
		                .text = reason,
		                .left = failed ? fw89_tr("documents.destination") : NULL,
		                .done = failed ? retry : NULL,
		                .icon = failed ? FW89_ICON_WARNING : FW89_ICON_FOLDER_SIMPLE,
		                .right = fw89_tr("ui.close")});
	} else
		fw89_screen_rebuild(d->screen);
}
static void start(struct archives *d, enum archive_action action) {
	d->action = action;

	const char *path = action == ARCHIVE_PACK && d->entries ? d->entries : d->path;
	d->job = archive_job_start(action, path, d->at, d->index, &d->err);
	d->busy = d->job != NULL;
	if (!d->busy && action == ARCHIVE_EXTRACT) {
		/* The document is open and stays so. */
		d->err = 0;
		fw89_error(fw89_tr("tools.failed"));
	}
	fw89_screen_rebuild(d->screen);
	if (d->busy && action == ARCHIVE_EXTRACT) {
		d->total = bytes_of(d);
		d->started = fw89_ms();
	}
}
static void clear(struct archives *d) {
	if (d->job) {
		archive_job_drop(d->job);
		d->job = NULL;
	}
	hide_progress(d);
	d->busy = false;
	archive_members_free(d->members, d->count);
	free(d->entries);
	d->entries = NULL;
	d->members = NULL;
	d->count = d->focus = 0;
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct archives *d = fw89_screen_ctx(s);
	struct member *m = &d->members[i];
	static char size[48];
	r->label = m->name;
	r->flags = FW89_ROW_DATA;
	r->icon = m->size == -2 ? FW89_ICON_FOLDER_SIMPLE : FW89_ICON_FILE;
	if (m->size >= 0) {
		fw89_format_size(size, sizeof(size), (uint64_t)m->size);
		r->sub = size;
	}
}
static void build(fw89_screen *s) {
	struct archives *d = fw89_screen_ctx(s);
	const char *back = fw89_tr("ui.back");
	fw89_title_data(s, fw89_path_name(d->path));
	fw89_softkeys(s, NULL, FW89_ICON_NONE, back);
	if (d->busy) {
		fw89_empty(s, FW89_ICON_FILE,
		        fw89_tr(d->action == ARCHIVE_PACK      ? "documents.packing"
		                : d->action == ARCHIVE_EXTRACT ? "documents.extracting"
		                                               : "documents.loading"),
		        NULL);
	} else if (d->err) {
		fw89_empty(s, FW89_ICON_WARNING,
		        fw89_tr(d->action == ARCHIVE_PACK
		                        ? (d->err == -EEXIST ? "documents.exists" : "documents.pack_failed")
		                : d->err == -ENOTSUP                            ? "documents.password"
		                : d->action == ARCHIVE_LIST && d->err == -EFBIG ? "documents.too_many"
		                                                                : "documents.error"),
		        NULL);
	} else if (d->count) {
		fw89_list(s, d->count, FW89_ROW_DOUBLE, row, d->focus);
		fw89_softkeys(s, fw89_tr("documents.all"), FW89_ICON_CHECK, back);
	} else
		fw89_empty(s, FW89_ICON_FILE, fw89_tr("viewer.empty"), NULL);
}
static void free_dirs(struct archives *d) {
	while (d->ndirs)
		free(d->dirs[--d->ndirs]);
	free(d->dirs);
	d->dirs = NULL;
}
static int by_name(const void *a, const void *b) {
	return fw89_collate(*(char *const *)a, *(char *const *)b);
}
static const char *destination_name(bool card) {
	return fw89_tr(card ? "files.card" : FW89_DATA_VOLATILE ? "files.ram" : "files.phone");
}

static void pick_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct archives *d = fw89_screen_ctx(s);
	if (!*d->at) {
		r->label = destination_name(i != 0);
		r->icon = i ? FW89_ICON_SIM_CARD : FW89_ICON_DEVICE_MOBILE;
	} else if (!i) {
		r->label = fw89_tr("files.up");
		r->icon = FW89_ICON_ARROW_UP;
	} else {
		r->label = d->dirs[i - 1];
		r->flags = FW89_ROW_DATA;
		r->icon = FW89_ICON_FOLDER_SIMPLE | FW89_ICON_FILL;
	}
}
static void pick_build(fw89_screen *s) {
	struct archives *d = fw89_screen_ctx(s);
	free_dirs(d);
	fw89_title(s, fw89_tr("documents.destination"));
	DIR *dir = *d->at ? opendir(d->at) : NULL;
	if (!dir) {
		*d->at = 0;
		struct fw89_status st;
		fw89_status_get(&st);
		fw89_list(s, st.card == FW89_CARD_MOUNTED ? 2 : 1, FW89_ROW_SINGLE, pick_row, 0);
		fw89_list_path(s, fw89_tr("files.choose_drive"));
		fw89_softkeys(s, NULL, FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
		return;
	}
	struct dirent *e;
	char path[sizeof(d->at) + 32];
	while ((e = readdir(dir))) {
		struct stat st;
		const char *n = e->d_name;
		if (!strcmp(n, ".") || !strcmp(n, "..") ||
		        (!strcmp(d->at, FW89_DIR_DATA) &&
		                (!strcasecmp(n, "apps") || !strcasecmp(n, "cache") ||
		                        !strcasecmp(n, "settings"))) ||
		        fw89_path_join(path, sizeof(d->at), d->at, n) || lstat(path, &st) ||
		        !S_ISDIR(st.st_mode))
			continue;
		if (d->ndirs % 16 == 0) {
			void *m = realloc(d->dirs, (d->ndirs + 16) * sizeof(*d->dirs));
			if (!m)
				break;
			d->dirs = m;
		}
		if (!(d->dirs[d->ndirs] = strdup(n)))
			break;
		d->ndirs++;
	}
	closedir(dir);
	if (d->ndirs > 1)
		qsort(d->dirs, d->ndirs, sizeof(*d->dirs), by_name);
	bool card = fw89_path_within(d->at, FW89_DIR_CARD);
	snprintf(path, sizeof(path), "%s%s", destination_name(card),
	        d->at + strlen(card ? FW89_DIR_CARD : FW89_DIR_DATA));
	fw89_list(s, d->ndirs + 1, FW89_ROW_SINGLE, pick_row, 0);
	fw89_list_path(s, path);
	fw89_softkeys(s, fw89_tr("documents.unpack"), FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
}
static void pick_open(fw89_screen *s, unsigned i) {
	struct archives *d = fw89_screen_ctx(s);
	if (!*d->at)
		strcpy(d->at, i ? FW89_DIR_CARD : FW89_DIR_DATA);
	else if (!i) {
		char *slash = strrchr(d->at, '/');
		*slash = 0;
	} else if (i <= d->ndirs) {
		char next[sizeof(d->at)];
		if (fw89_path_join(next, sizeof(next), d->at, d->dirs[i - 1]))
			return;
		strcpy(d->at, next);
	}
	fw89_screen_rebuild(s);
}
static bool pick_key(fw89_screen *s, const struct fw89_key *k) {
	struct archives *d = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_SOFT_LEFT && *d->at) {
		fw89_screen_pop(s);
		start(d, ARCHIVE_EXTRACT);
	} else if (k->role == FW89_ROLE_LEFT && *d->at)
		pick_open(s, 0);
	else if (k->role == FW89_ROLE_RIGHT)
		pick_open(s, fw89_list_focus(s));
	else
		return false;
	return true;
}
static void pick_destroy(fw89_screen *s) {
	struct archives *d = fw89_screen_ctx(s);
	free_dirs(d);
	d->over = NULL;
}
static const struct fw89_screen_def picker = {.id = "extract-to",
        .build = pick_build,
        .activate = pick_open,
        .key = pick_key,
        .destroy = pick_destroy};
static void retry(fw89_screen *s, bool left) {
	struct archives *d = fw89_screen_ctx(s);
	if (left && d->action == ARCHIVE_EXTRACT) { /* not when another document has come since */
		*d->at = 0;
		d->over = fw89_screen_push(fw89_screen_app(s), &picker, d);
	}
}
static void ask(fw89_screen *s, int index) {
	struct archives *d = fw89_screen_ctx(s);
	d->focus = fw89_list_focus(s);
	d->index = index;
	strcpy(d->at, d->path);
	*strrchr(d->at, '/') = 0;
	/* Read-only source volumes must never be offered as extraction targets. */
	if (!fw89_path_within(d->at, FW89_DIR_DATA) && !fw89_path_within(d->at, FW89_DIR_CARD))
		*d->at = 0;
	d->over = fw89_screen_push(fw89_screen_app(s), &picker, d);
}
static void activate(fw89_screen *s, unsigned i) {
	struct archives *d = fw89_screen_ctx(s);
	if (!d->busy && i < d->count)
		ask(s, (int)i);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct archives *d = fw89_screen_ctx(s);
	if (d->busy && d->action == ARCHIVE_EXTRACT && k->type == FW89_KEY_PRESS &&
	        k->role == FW89_ROLE_SOFT_RIGHT) {
		cancelled(s); /* as in the dialog, before it shows */
		return true;
	}
	if (d->busy || d->err || k->type != FW89_KEY_PRESS)
		return false;
	if (d->count && k->role == FW89_ROLE_SOFT_LEFT) {
		ask(s, -1);
		return true;
	}
	return false;
}
static const struct fw89_screen_def screen = {
        .id = "archives", .build = build, .activate = activate, .key = key};
static int create(fw89_app *app) {
	struct archives *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	fw89_app_set_data(app, d);
	d->timer = fw89_timer_start(app, 100, true, poll_job, d);
	d->screen = fw89_screen_push(app, &screen, d);
	return d->timer && d->screen ? 0 : -ENOMEM;
}
static void open_archive(fw89_app *app, const char *path) {
	struct archives *d = fw89_app_data(app);
	bool pack = path && !strncmp(path, "zip:", 4);
	if (pack)
		path += 4;
	size_t len = path ? strcspn(path, "\n") : 0;
	bool several = pack && path[len];
	if (!len || path[0] != '/' || len >= sizeof(d->path) - (pack ? 4 : 0) || (path[len] && !pack))
		return;
	if (d->over) /* it is about the document before */
		fw89_screen_pop(d->over);
	clear(d);
	snprintf(d->path, sizeof(d->path), "%.*s", (int)len, path);
	if (several && !(d->entries = strdup(path))) {
		d->err = -ENOMEM;
		fw89_screen_rebuild(d->screen);
		return;
	}
	start(d, pack ? ARCHIVE_PACK : ARCHIVE_LIST);
}
static void destroy(fw89_app *app) {
	struct archives *d = fw89_app_data(app);
	if (d) {
		clear(d);
		free(d);
	}
}
static int command(fw89_app *app, int argc, char *argv[]) {
	struct archives *d = fw89_app_data(app);
	if (argc != 1 || strcmp(argv[0], "state"))
		return -1;
	if (d->busy)
		printf("archives: busy\n");
	else
		printf("archives: entries %u error %d\n", d->count, d->err);
	return 0;
}

const struct fw89_app_def fw89_app_archives = {.id = "archives",
        .name = "archives.name",
        .icon = FW89_ICON_FILE_ZIP,
        .menu_hidden = true,
        .create = create,
        .open = open_archive,
        .command = command,
        .destroy = destroy};
