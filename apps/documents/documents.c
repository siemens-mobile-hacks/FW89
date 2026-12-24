/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <fw89/fw89.h>
#include "pdf.h"
#include "pdfjob.h"

enum action {
	OPEN_PDF,
	PAGE,
	LIST,
	PACK,
	EXTRACT
};
struct member {
	char *name;
	int64_t size;
};
struct documents {
	fw89_screen *screen, *over; /* over: the picker or page screen on it */
	fw89_timer *timer;
	pthread_t worker; /* the archive's: cancelled at once, joined */
	struct pdf_job *pj; /* a PDF's: dropped, not joined */
	atomic_bool done, cancel;
	bool busy;
	enum action action;
	int err, index;
	char path[512], dest[512], at[512];
	char **dirs;
	unsigned ndirs;
	struct member *members;
	unsigned count, focus, page, target;
	struct pdf *pdf;
	char *text;
	struct fw89_picture *scan;
	struct fw89_picture_opts box;
};

static int visit(void *ctx, const char *name, int64_t size) {
	struct documents *d = ctx;
	if (strlen(name) >= 256)
		return -ENAMETOOLONG;
	if (d->count % 32 == 0) {
		void *m = realloc(d->members, (d->count + 32) * sizeof(*d->members));
		if (!m)
			return -ENOMEM;
		d->members = m;
	}
	char *copy = strdup(name);
	if (!copy)
		return -ENOMEM;
	d->members[d->count++] = (struct member){copy, size};
	return 0;
}
static bool cancelled(void *ctx) {
	struct documents *d = ctx;
	return atomic_load(&d->cancel);
}
static void *run(void *ctx) {
	struct documents *d = ctx;
	if (d->action == PACK) {
		d->err = fw89_archive_zip(d->path, cancelled, d);
	} else if (d->action == LIST) {
		d->err = fw89_archive_read(d->path, NULL, -1, visit, cancelled, d);
	} else {
		for (int i = 1; i <= 99; i++) {
			int len = snprintf(
			        d->dest, sizeof(d->dest), "%s/%s.out%d", d->at, fw89_path_name(d->path), i);
			if (len >= (int)sizeof(d->dest)) {
				d->err = -ENAMETOOLONG;
				break;
			}
			d->err = fw89_archive_read(d->path, d->dest, d->index, NULL, cancelled, d);
			if (d->err != -EEXIST)
				break;
		}
	}
	atomic_store(&d->done, true);
	return NULL;
}
static void start(struct documents *d, enum action action);

static void retry(fw89_screen *s, bool left);
static const char *failure(struct documents *d) {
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
		default:
			return fw89_tr("files.err_io");
	}
}
static void poll_job(void *ctx) {
	struct documents *d = ctx;
	if (!d->busy)
		return;
	if (d->pj) {
		if (!pdf_job_done(d->pj))
			return;
		d->err = pdf_job_finish(d->pj, &d->pdf, &d->text, &d->scan);
		d->pj = NULL;
	} else {
		if (!atomic_load(&d->done))
			return;
		pthread_join(d->worker, NULL);
	}
	d->busy = false;
	if (d->action == PACK && !d->err) {
		strcat(d->path, ".zip");
		start(d, LIST);
		return;
	}
	if (d->action == EXTRACT) {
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
static void start(struct documents *d, enum action action) {
	d->action = action;
	if (action == OPEN_PDF || action == PAGE) {
		int err;
		free(d->text);
		d->text = NULL;
		fw89_picture_close(d->scan);
		d->scan = NULL;
		d->pj = pdf_job_start(d->path, d->pdf, d->page, &d->box, &err);
		d->busy = d->pj != NULL;
		if (d->busy)
			d->pdf = NULL;
		d->err = err;
		fw89_screen_rebuild(d->screen);
		return;
	}
	atomic_store(&d->done, false);
	atomic_store(&d->cancel, false);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	int r = pthread_attr_setstacksize(&attr, 65536);
	if (!r)
		r = pthread_create(&d->worker, &attr, run, d);
	pthread_attr_destroy(&attr);
	d->busy = !r;
	if (r)
		d->err = -r;
	fw89_screen_rebuild(d->screen);
}
static void clear(struct documents *d) {
	if (d->pj) {
		pdf_job_drop(d->pj);
		d->pj = NULL;
	} else if (d->busy) {
		atomic_store(&d->cancel, true);
		pthread_join(d->worker, NULL);
	}
	d->busy = false;
	for (unsigned i = 0; i < d->count; i++)
		free(d->members[i].name);
	free(d->members);
	d->members = NULL;
	d->count = d->page = d->focus = 0;
	fw89_picture_close(d->scan);
	d->scan = NULL;
	pdf_close(d->pdf);
	d->pdf = NULL;
	free(d->text);
	d->text = NULL;
}
static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct documents *d = fw89_screen_ctx(s);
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
	struct documents *d = fw89_screen_ctx(s);
	const char *back = fw89_tr("ui.back");
	fw89_title_data(s, fw89_path_name(d->path));
	fw89_softkeys(s, NULL, FW89_ICON_NONE, back);
	if (d->busy) {
		fw89_empty(s, FW89_ICON_FILE,
		        fw89_tr(d->action == PACK      ? "documents.packing"
				        : d->action == EXTRACT ? "documents.extracting"
				                               : "documents.loading"),
		        NULL);
	} else if (d->err) {
		fw89_empty(s, FW89_ICON_WARNING,
		        fw89_tr(d->action == PACK
		                        ? (d->err == -EEXIST ? "documents.exists" : "documents.pack_failed")
						: d->action == OPEN_PDF && d->err == -ENOTSUP ? "documents.encrypted"
								                                      : "documents.error"),
		        NULL);
	} else if (d->pdf) {
		char pill[24];
		snprintf(pill, sizeof(pill), "%u/%u", d->page + 1, pdf_pages(d->pdf));
		fw89_title_pill(s, pill);
		if (d->text)
			fw89_textview(s, d->text);
		else if (d->scan) {
			struct fw89_picture *pic = d->scan;
			fw89_el root = fw89_panel(s, FW89_GAP_0);
			fw89_el_image(s, root, FW89_EL_CENTER, pic->px, (int)pic->w, (int)pic->h, (int)pic->w);
		} else
			fw89_empty(s, FW89_ICON_FILE_TEXT, fw89_tr("documents.no_text"), NULL);
		if (pdf_pages(d->pdf) > 1)
			fw89_softkeys(s, fw89_tr("documents.pages"), FW89_ICON_NONE, back);
	} else if (d->count) {
		fw89_list(s, d->count, FW89_ROW_DOUBLE, row, d->focus);
		fw89_softkeys(s, fw89_tr("documents.all"), FW89_ICON_CHECK, back);
	} else
		fw89_empty(s, FW89_ICON_FILE, fw89_tr("viewer.empty"), NULL);
}
static void free_dirs(fw89_screen *s) {
	struct documents *d = fw89_screen_ctx(s);
	d->over = NULL;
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
	struct documents *d = fw89_screen_ctx(s);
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
	struct documents *d = fw89_screen_ctx(s);
	free_dirs(s);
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
	fw89_softkeys(s, fw89_tr(d->index < 0 ? "documents.all" : "documents.extract"),
	        FW89_ICON_FOLDER_OPEN, fw89_tr("ui.cancel"));
}
static void pick_open(fw89_screen *s, unsigned i) {
	struct documents *d = fw89_screen_ctx(s);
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
	struct documents *d = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	if (k->role == FW89_ROLE_SOFT_LEFT && *d->at) {
		fw89_screen_pop(s);
		start(d, EXTRACT);
	} else if (k->role == FW89_ROLE_LEFT && *d->at)
		pick_open(s, 0);
	else if (k->role == FW89_ROLE_RIGHT)
		pick_open(s, fw89_list_focus(s));
	else
		return false;
	return true;
}
static const struct fw89_screen_def picker = {.id = "extract-to",
        .build = pick_build,
        .activate = pick_open,
        .key = pick_key,
        .destroy = free_dirs};
static void retry(fw89_screen *s, bool left) {
	struct documents *d = fw89_screen_ctx(s);
	if (left && d->action == EXTRACT) { /* not when another document has come since */
		*d->at = 0;
		d->over = fw89_screen_push(fw89_screen_app(s), &picker, d);
	}
}
static void ask(fw89_screen *s, int index) {
	struct documents *d = fw89_screen_ctx(s);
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
	struct documents *d = fw89_screen_ctx(s);
	if (!d->busy && i < d->count)
		ask(s, (int)i);
}
static bool jump_key(fw89_screen *s, const struct fw89_key *k) {
	struct documents *d = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	int digit = fw89_key_digit(k);
	if (digit >= 0) {
		if (d->target < 1000)
			d->target = d->target * 10 + (unsigned)digit;
	} else if (k->role == FW89_ROLE_SOFT_RIGHT && d->target) {
		d->target /= 10;
	} else if (k->role == FW89_ROLE_CENTER || k->role == FW89_ROLE_SOFT_LEFT) {
		if (!d->target || d->target > pdf_pages(d->pdf)) {
			fw89_toast(fw89_tr("documents.invalid"), FW89_ICON_WARNING);
			return true;
		}
		d->page = d->target - 1;
		fw89_screen_pop(s);
		start(d, PAGE);
		return true;
	} else
		return false;
	fw89_screen_rebuild(s);
	return true;
}
static void jump_build(fw89_screen *s) {
	struct documents *d = fw89_screen_ctx(s);
	char range[32], num[12] = "_";
	snprintf(range, sizeof(range), "1 - %u", pdf_pages(d->pdf));
	if (d->target)
		snprintf(num, sizeof(num), "%u", d->target);
	fw89_title(s, fw89_tr("documents.jump"));
	fw89_empty(s, FW89_ICON_FILE_TEXT, num, range);
	fw89_softkeys(
	        s, fw89_tr("ui.ok"), FW89_ICON_CHECK, fw89_tr(d->target ? "ui.clear" : "ui.back"));
}
static void jump_destroy(fw89_screen *s) {
	struct documents *d = fw89_screen_ctx(s);
	d->over = NULL;
}
static const struct fw89_screen_def jump_screen = {
        .id = "page", .build = jump_build, .key = jump_key, .destroy = jump_destroy};

static void page_choice(fw89_screen *s, int choice) {
	struct documents *d = fw89_screen_ctx(s);
	if (choice < 0 || d->busy || !d->pdf)
		return;
	if (!choice) {
		d->target = 0;
		d->over = fw89_screen_push(fw89_screen_app(s), &jump_screen, d);
		return;
	}
	d->page = choice == 2 ? pdf_pages(d->pdf) - 1 : 0;
	start(d, PAGE);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct documents *d = fw89_screen_ctx(s);
	if (d->busy || d->err || k->type != FW89_KEY_PRESS)
		return false;
	if (d->pdf && pdf_pages(d->pdf) > 1) {
		if (k->role == FW89_ROLE_SOFT_LEFT) {
			const char *items[] = {fw89_tr("documents.jump"), fw89_tr("documents.first"),
			        fw89_tr("documents.last")};
			fw89_sheet(s, fw89_tr("documents.pages"), items, 3, 0, page_choice);
			return true;
		}
		if (k->role == FW89_ROLE_RIGHT && d->page + 1 < pdf_pages(d->pdf))
			d->page++;
		else if (k->role == FW89_ROLE_LEFT && d->page)
			d->page--;
		else
			return false;
		start(d, PAGE);
		return true;
	}
	if (d->count && k->role == FW89_ROLE_SOFT_LEFT) {
		ask(s, -1);
		return true;
	}
	return false;
}
static const struct fw89_screen_def screen = {
        .id = "documents", .build = build, .activate = activate, .key = key};
static int create(fw89_app *app) {
	struct documents *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	fw89_app_set_data(app, d);
	int pad = 2 * fw89_ui_size(FW89_SIZE_PAD);
	d->box.max_w = (unsigned)(fw89_ui_size(FW89_SIZE_SCREEN_W) - pad);
	d->box.max_h = (unsigned)(fw89_ui_size(FW89_SIZE_SCREEN_H) - fw89_ui_size(FW89_SIZE_HEADER) -
	                          fw89_ui_size(FW89_SIZE_STATUS_BAR) -
	                          fw89_ui_size(FW89_SIZE_SOFTKEY_BAR) - pad);
	d->timer = fw89_timer_start(app, 100, true, poll_job, d);
	d->screen = fw89_screen_push(app, &screen, d);
	return d->timer && d->screen ? 0 : -ENOMEM;
}
static void open_document(fw89_app *app, const char *path) {
	struct documents *d = fw89_app_data(app);
	bool pack = path && !strncmp(path, "zip:", 4);
	if (pack)
		path += 4;
	if (!path || path[0] != '/' || strlen(path) >= sizeof(d->path) - (pack ? 4 : 0))
		return;
	if (d->over) /* it is about the document before */
		fw89_screen_pop(d->over);
	clear(d);
	strcpy(d->path, path);
	start(d, pack ? PACK : !strcasecmp(fw89_path_ext(path), "pdf") ? OPEN_PDF : LIST);
}
static void destroy(fw89_app *app) {
	struct documents *d = fw89_app_data(app);
	if (d) {
		clear(d);
		free(d);
	}
}
static int command(fw89_app *app, int argc, char *argv[]) {
	struct documents *d = fw89_app_data(app);
	if (argc != 1 || strcmp(argv[0], "state"))
		return -1;
	if (d->busy)
		printf("documents: busy\n");
	else
		printf("documents: page %u/%u entries %u error %d\n", d->pdf ? d->page + 1 : 0,
		        pdf_pages(d->pdf), d->count, d->err);
	return 0;
}

const struct fw89_app_def fw89_app_documents = {.id = "documents",
        .name = "documents.name",
        .icon = FW89_ICON_BOOK_OPEN,
        .menu_hidden = true,
        .create = create,
        .open = open_document,
        .command = command,
        .destroy = destroy};
