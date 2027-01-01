/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/fw89.h>
#include "pdf.h"
#include "pdfjob.h"

struct pdfviewer {
	fw89_screen *screen, *over;
	int timer;
	struct pdf_job *job;
	bool reflow;
	int err;
	char path[512];
	unsigned page, target;
	struct pdf *pdf;
	char *text;
	struct bitmap *scan;
	struct fw89_picture_options box;
};

static void poll_job(void *ctx) {
	struct pdfviewer *d = ctx;
	if (!d->job || !pdf_job_done(d->job))
		return;
	d->err = pdf_job_finish(d->job, &d->pdf, &d->text, &d->scan);
	d->job = NULL;
	fw89_screen_rebuild(d->screen);
}

static void show_page(struct pdfviewer *d, unsigned page) {
	d->job = pdf_job_start(
	        d->path, d->pdf, page, &d->box, &d->err, fw89_screen_app(d->screen), d->timer);
	if (d->job) {
		d->page = page;
		d->pdf = NULL;
		free(d->scan);
		d->scan = NULL;
		free(d->text);
		d->text = NULL;
	} else if (d->pdf) {
		d->err = 0;
		fw89_error_show(fw89_tr("tools.failed"));
	}
	fw89_screen_rebuild(d->screen);
}
static void clear(struct pdfviewer *d) {
	if (d->job) {
		pdf_job_drop(d->job);
		d->job = NULL;
	}
	d->page = 0;
	d->reflow = false;
	free(d->scan);
	d->scan = NULL;
	pdf_close(d->pdf);
	d->pdf = NULL;
	free(d->text);
	d->text = NULL;
}
static const char *reason(const struct pdfviewer *d) {
	switch (d->err) {
	case -EFBIG:
		return fw89_tr("documents.pdf_large");
	case -ENOMEM:
		return fw89_tr("ui.no_memory");
	case -EINVAL:
	case -ENOTSUP:
		return NULL;
	}
	if (fw89_path_is_within(d->path, FW89_FOLDER_CARD) && fw89_card_get_state() != FW89_CARD_MOUNTED)
		return fw89_tr("files.err_removed");
	return d->err == -ENOENT ? fw89_tr("files.err_gone") : NULL;
}
static void build(fw89_screen *s) {
	struct pdfviewer *d = fw89_screen_data(s);
	const char *back = fw89_tr("ui.back");
	fw89_title_data(s, fw89_path_file_name(d->path));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, back);
	if (d->job) {
		fw89_screen_set_empty_message(s, FW89_ICON_FILE_PDF, fw89_tr("documents.loading"), NULL);
	} else if (d->err) {
		fw89_screen_set_empty_message(s, FW89_ICON_WARNING,
		        fw89_tr(d->err == -ENOTSUP ? "documents.encrypted" : "documents.error"), reason(d));
	} else if (d->pdf) {
		char pill[24];
		snprintf(pill, sizeof(pill), "%u/%u", d->page + 1, pdf_pages(d->pdf));
		fw89_screen_set_title_badge(s, pill);
		if (d->text && (d->reflow || !d->scan))
			fw89_textview(s, d->text);
		else if (d->scan) {
			struct bitmap *pic = d->scan;
			fw89_element root = fw89_screen_set_panel(s, FW89_GAP_0);
			fw89_element box = fw89_panel_add_box(s, root, FW89_ELEMENT_FILL | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
			fw89_panel_add_image(s, box, 0, pic->px, pic->w, pic->h, pic->w);
		} else
			fw89_screen_set_empty_message(s, FW89_ICON_FILE_TEXT, fw89_tr("documents.no_text"), NULL);
		int icon = d->text && d->scan ? (d->reflow ? FW89_ICON_FILE_IMAGE : FW89_ICON_FILE_TEXT)
		                              : FW89_ICON_NONE;
		fw89_screen_set_softkeys(s, pdf_pages(d->pdf) > 1 ? fw89_tr("documents.pages") : NULL, icon, back);
	}
}
static bool jump_key(fw89_screen *s, const struct fw89_key *k) {
	struct pdfviewer *d = fw89_screen_data(s);
	if (k->type != FW89_KEY_PRESS)
		return false;
	int digit = fw89_key_digit(k);
	if (digit >= 0) {
		if (d->target < 1000)
			d->target = d->target * 10 + (unsigned)digit;
	} else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT && d->target) {
		d->target /= 10;
	} else if (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		if (!d->target || d->target > pdf_pages(d->pdf)) {
			fw89_toast_show(fw89_tr("documents.invalid"), FW89_ICON_WARNING);
			return true;
		}
		fw89_screen_pop(s);
		show_page(d, d->target - 1);
		return true;
	} else
		return false;
	fw89_screen_rebuild(s);
	return true;
}
static void jump_build(fw89_screen *s) {
	struct pdfviewer *d = fw89_screen_data(s);
	char range[32], num[12] = "_";
	snprintf(range, sizeof(range), "1 - %u", pdf_pages(d->pdf));
	if (d->target)
		snprintf(num, sizeof(num), "%u", d->target);
	fw89_screen_set_title(s, fw89_tr("documents.jump"));
	fw89_screen_set_empty_message(s, FW89_ICON_FILE_TEXT, num, range);
	fw89_screen_set_softkeys(
	        s, fw89_tr("ui.ok"), FW89_ICON_CHECK, fw89_tr(d->target ? "ui.clear" : "ui.back"));
}
static void jump_destroy(fw89_screen *s) {
	struct pdfviewer *d = fw89_screen_data(s);
	d->over = NULL;
}
static const struct fw89_screen_definition jump_screen = {
        .id = "page", .build = jump_build, .key = jump_key, .destroy = jump_destroy};

static void page_choice(fw89_screen *s, int choice) {
	struct pdfviewer *d = fw89_screen_data(s);
	if (choice < 0 || d->job || !d->pdf)
		return;
	if (!choice) {
		d->target = 0;
		d->over = fw89_screen_push(fw89_screen_app(s), &jump_screen, d);
		return;
	}
	show_page(d, choice == 2 ? pdf_pages(d->pdf) - 1 : 0);
}
static bool key(fw89_screen *s, const struct fw89_key *k) {
	struct pdfviewer *d = fw89_screen_data(s);
	if (d->job || d->err || k->type != FW89_KEY_PRESS)
		return false;
	if (d->pdf && d->text && d->scan && k->role == FW89_KEY_ROLE_CENTER) {
		d->reflow = !d->reflow;
		fw89_screen_rebuild(s);
		return true;
	}
	if (d->pdf && pdf_pages(d->pdf) > 1) {
		if (k->role == FW89_KEY_ROLE_SOFT_LEFT) {
			const char *items[] = {fw89_tr("documents.jump"), fw89_tr("documents.first"),
			        fw89_tr("documents.last")};
			fw89_sheet(s, fw89_tr("documents.pages"), items, 3, 0, page_choice);
			return true;
		}
		if (k->role == FW89_KEY_ROLE_RIGHT && d->page + 1 < pdf_pages(d->pdf))
			show_page(d, d->page + 1);
		else if (k->role == FW89_KEY_ROLE_LEFT && d->page)
			show_page(d, d->page - 1);
		else
			return false;
		return true;
	}
	return false;
}
static const struct fw89_screen_definition screen = {.id = "pdfviewer", .build = build, .key = key};
static int create(fw89_app *app) {
	struct pdfviewer *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	fw89_app_set_data(app, d);
	int pad = 2 * fw89_theme_size(FW89_SIZE_SIDE_PADDING);
	d->box.max_width = (unsigned)(fw89_theme_size(FW89_SIZE_SCREEN_W) - pad);
	d->box.max_height = (unsigned)(fw89_theme_size(FW89_SIZE_SCREEN_H) - fw89_theme_size(FW89_SIZE_TITLE_HEIGHT) -
	                          fw89_theme_size(FW89_SIZE_STATUS_BAR_HEIGHT) -
	                          fw89_theme_size(FW89_SIZE_SOFTKEY_BAR_HEIGHT) - pad);
	d->timer = fw89_app_listen(app, poll_job, d);
	d->screen = fw89_screen_push(app, &screen, d);
	return d->timer > 0 && d->screen ? 0 : -ENOMEM;
}
static void open_pdf(fw89_app *app, const char *path) {
	struct pdfviewer *d = fw89_app_data(app);
	if (!path || path[0] != '/' || strlen(path) >= sizeof(d->path))
		return;
	if (d->over) /* it is about the document before */
		fw89_screen_pop(d->over);
	clear(d);
	strcpy(d->path, path);
	show_page(d, 0);
}
static void destroy(fw89_app *app) {
	struct pdfviewer *d = fw89_app_data(app);
	if (d) {
		clear(d);
		free(d);
	}
}
static int command(fw89_app *app, int argc, char *argv[]) {
	struct pdfviewer *d = fw89_app_data(app);
	if (argc != 1 || strcmp(argv[0], "state"))
		return -1;
	if (d->job)
		printf("pdfviewer: busy\n");
	else
		printf("pdfviewer: page %u/%u error %d\n", d->pdf ? d->page + 1 : 0, pdf_pages(d->pdf),
		        d->err);
	return 0;
}

const struct fw89_app_definition fw89_app_pdfviewer = {.id = "pdfviewer",
        .name = "pdfviewer.name",
        .icon = FW89_ICON_FILE_PDF,
        .hidden_in_menu = true,
        .create = create,
        .open = open_pdf,
        .console_command = command,
        .destroy = destroy};
