/* SPDX-License-Identifier: MIT */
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
	fw89_screen *screen;
	fw89_timer *timer;
	pthread_t worker;
	atomic_bool done, cancel;
	bool busy;
	enum action action;
	int err, index;
	char path[256], dest[256];
	struct member *members;
	unsigned count, focus, page;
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
	if (d->action == OPEN_PDF || d->action == PAGE) {
		if (d->action == OPEN_PDF)
			d->pdf = pdf_open(d->path);
		free(d->text);
		d->text = pdf_text(d->pdf, d->page);
		fw89_picture_close(d->scan);
		d->scan = NULL;
		if (!d->text) {
			size_t len;
			const void *jpeg = pdf_scan(d->pdf, d->page, &len);
			if (jpeg)
				fw89_picture_open_mem(jpeg, len, &d->box, &d->scan);
		}
		d->err = d->pdf ? 0 : -EINVAL;
	} else if (d->action == PACK) {
		d->err = fw89_archive_zip(d->path, cancelled, d);
	} else if (d->action == LIST) {
		d->err = fw89_archive_read(d->path, NULL, -1, visit, cancelled, d);
	} else {
		for (int i = 1; i <= 99; i++) {
			int len = snprintf(d->dest, sizeof(d->dest), "%s.out%d", d->path, i);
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

static void poll_job(void *ctx) {
	struct documents *d = ctx;
	if (!d->busy || !atomic_load(&d->done))
		return;
	pthread_join(d->worker, NULL);
	d->busy = false;
	if (d->action == PACK && !d->err) {
		strcat(d->path, ".zip");
		start(d, LIST);
		return;
	}
	if (d->action == EXTRACT) {
		bool failed = d->err != 0;
		d->err = 0;
		fw89_screen_rebuild(d->screen);
		fw89_dialog_show(d->screen,
		        &(struct fw89_dialog){
		                .title = fw89_tr(failed ? "documents.failed" : "documents.saved"),
		                .name = fw89_path_name(d->dest),
		                .icon = failed ? FW89_ICON_WARNING : FW89_ICON_FOLDER_SIMPLE,
		                .right = fw89_tr("ui.close")});
	} else
		fw89_screen_rebuild(d->screen);
}
static void start(struct documents *d, enum action action) {
	d->action = action;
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
	if (d->busy) {
		atomic_store(&d->cancel, true);
		pthread_join(d->worker, NULL);
		d->busy = false;
	}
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
static void confirm(fw89_screen *s, bool left) {
	struct documents *d = fw89_screen_ctx(s);
	if (left && !d->busy)
		start(d, EXTRACT);
}
static void ask(fw89_screen *s, int index) {
	struct documents *d = fw89_screen_ctx(s);
	d->focus = fw89_list_focus(s);
	d->index = index;
	fw89_dialog_show(
	        s, &(struct fw89_dialog){.icon = FW89_ICON_FOLDER_SIMPLE,
	                   .title = fw89_tr(index < 0 ? "documents.all" : "documents.extract"),
	                   .name = index < 0 ? fw89_path_name(d->path) : d->members[index].name,
	                   .text = fw89_tr("documents.destination"),
	                   .left = fw89_tr("ui.ok"),
	                   .right = fw89_tr("ui.cancel"),
	                   .done = confirm});
}
static void activate(fw89_screen *s, unsigned i) {
	struct documents *d = fw89_screen_ctx(s);
	if (!d->busy && i < d->count)
		ask(s, (int)i);
}
static void page_choice(fw89_screen *s, int choice) {
	struct documents *d = fw89_screen_ctx(s);
	if (choice < 0 || d->busy)
		return;
	d->page = choice ? pdf_pages(d->pdf) - 1 : 0;
	start(d, PAGE);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct documents *d = fw89_screen_ctx(s);
	if (d->busy || d->err || k->type != FW89_KEY_PRESS)
		return false;
	if (d->pdf && pdf_pages(d->pdf) > 1) {
		if (k->role == FW89_ROLE_SOFT_LEFT) {
			const char *items[] = {fw89_tr("documents.first"), fw89_tr("documents.last")};
			fw89_sheet(s, fw89_tr("documents.pages"), items, 2, 0, page_choice);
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
	if (!path || path[0] != '/' || strlen(path) >= sizeof(d->path))
		return;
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
        .icon = FW89_ICON_FILE_TEXT,
        .menu_hidden = true,
        .create = create,
        .open = open_document,
        .command = command,
        .destroy = destroy};
