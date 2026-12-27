/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/system/fonts.h>
#include "settings.h"

static void failed(int r) {
	fw89_error(fw89_tr(r == -EFBIG    ? "fonts.large"
	                   : r == -ENOSPC ? "fonts.full"
	                   : r == -EEXIST ? "fonts.exists"
	                   : r == -EINVAL ? "fonts.invalid"
	                                  : "fonts.failed"));
}

struct preview {
	char name[FW89_FONT_NAME];
	struct fw89_font_job *job;
	fw89_timer *timer;
	uint16_t *pixels;
};

static void preview_build(fw89_screen *s) {
	struct preview *p = fw89_screen_ctx(s);
	fw89_title_data(s, p->name);
	fw89_el root = fw89_panel(s, FW89_GAP_0);
	int w, h;
	fw89_panel_area(s, &w, &h);
	free(p->pixels);
	p->pixels = malloc(w * h * sizeof(uint16_t));
	if (p->pixels)
		fw89_font_preview(
		        p->job, p->pixels, w, h, fw89_rgb565(FW89_C_TEXT), fw89_rgb565(FW89_C_SURFACE));
	fw89_el_image(s, root, 0, p->pixels, w, h, w);
	fw89_softkeys(s, fw89_tr("theme.install"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}

static void stop(fw89_screen *s) {
	struct preview *p = fw89_screen_ctx(s);
	fw89_timer_stop(p->timer);
	p->timer = NULL;
}

static void destroy(fw89_screen *s) {
	struct preview *p = fw89_screen_ctx(s);
	stop(s);
	fw89_font_close(p->job);
	free(p->pixels);
	free(p);
}

static void step(void *ctx) {
	fw89_screen *s = ctx;
	struct preview *p = fw89_screen_ctx(s);
	uint32_t start = fw89_ms();
	int r;
	do
		r = fw89_font_step(p->job);
	while (r >= 0 && r < 1000 && fw89_ms() - start < 25);
	if (r >= 0 && r < 1000) {
		fw89_progress_update(s, p->name, NULL, r / 10, NULL);
		return;
	}
	stop(s);
	fw89_progress_close(s);
	if (r == 1000)
		r = fw89_font_install(p->job);
	fw89_screen_pop(s);
	if (r < 0)
		failed(r);
	else
		fw89_toast(fw89_tr("fonts.done"), FW89_ICON_CHECK_CIRCLE);
}

static bool install(fw89_screen *s, const struct fw89_key *k) {
	struct preview *p = fw89_screen_ctx(s);
	if (k->type != FW89_KEY_PRESS ||
	        (k->role != FW89_ROLE_CENTER && k->role != FW89_ROLE_SOFT_LEFT))
		return false;
	if (p->timer)
		return true;
	p->timer = fw89_timer_start(fw89_screen_app(s), 1, true, step, s);
	if (!p->timer)
		failed(-ENOMEM);
	else
		fw89_progress_show(s, FW89_ICON_FILE_TEXT, fw89_tr("fonts.install"), stop);
	return true;
}

static const struct fw89_screen_def preview_def = {
        .id = "font-preview", .build = preview_build, .destroy = destroy, .key = install};

void fonts_import(fw89_app *app, const char *path) {
	struct preview *p = calloc(1, sizeof(*p));
	if (!p) {
		failed(-ENOMEM);
		return;
	}
	int r = fw89_font_open(path, &p->job);
	snprintf(p->name, sizeof(p->name), "%s", fw89_path_name(path));
	if (!r && fw89_screen_push(app, &preview_def, p))
		return;
	fw89_font_close(p->job);
	free(p);
	failed(r ? r : -ENOMEM);
}

enum {
	INSTALL = FW89_FONT_ROLES,
	RESET,
	REMOVE,
	COUNT
};
static const char *const keys[COUNT] = {"fonts.normal", "fonts.bold", "fonts.clock",
        "fonts.install", "fonts.reset", "fonts.remove"};
struct options {
	char names[FW89_FONT_SLOTS + 1][FW89_FONT_NAME];
	unsigned slots[FW89_FONT_SLOTS + 1], action, chosen;
};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct options *o = fw89_screen_ctx(s);
	r->label = fw89_tr(keys[i]);
	if (i < FW89_FONT_ROLES) {
		unsigned id = fw89_font_selected(i);
		r->kind = FW89_ROW_DOUBLE;
		r->sub = id ? o->names[id] : fw89_tr("fonts.default");
		r->flags = FW89_ROW_DATA2;
		r->tail = FW89_TAIL_NEXT;
	} else {
		r->kind = FW89_ROW_SINGLE;
		r->icon = i == REMOVE ? FW89_ICON_TRASH : FW89_ICON_FILE_TEXT;
	}
}

static void build(fw89_screen *s) {
	struct options *o = fw89_screen_ctx(s);
	bool any = false;
	for (unsigned i = 1; i <= FW89_FONT_SLOTS; i++) {
		if (fw89_font_name(i, o->names[i]))
			o->names[i][0] = 0;
		else
			any = true;
	}
	fw89_title(s, fw89_tr("fonts.title"));
	fw89_list(s, any ? COUNT : REMOVE, -1, row, 0);
	fw89_softkeys(s, fw89_tr("ui.select"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void update(fw89_screen *s, int r) {
	if (r < 0)
		failed(r);
	else
		fw89_screen_rebuild(s);
}
static void remove_done(fw89_screen *s, bool yes) {
	struct options *o = fw89_screen_ctx(s);
	if (yes)
		update(s, fw89_font_remove(o->chosen));
}
static void chosen(fw89_screen *s, int i) {
	struct options *o = fw89_screen_ctx(s);
	if (i < 0)
		return;
	o->chosen = o->slots[i];
	if (o->action != REMOVE)
		update(s, fw89_font_select(o->action, o->chosen));
	else {
		struct fw89_dialog dialog = {.icon = FW89_ICON_TRASH,
		        .tone = FW89_TONE_DANGER,
		        .title = fw89_tr("fonts.ask"),
		        .name = o->names[o->chosen],
		        .left = fw89_tr("theme.delete"),
		        .right = fw89_tr("ui.cancel"),
		        .done = remove_done};
		fw89_dialog_show(s, &dialog);
	}
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)ctx;
	char file[512];
	fw89_app *app = fw89_screen_app(s);
	snprintf(file, sizeof(file), "%s", path);
	fw89_screen_pop(s);
	fonts_import(app, file);
	return false;
}
static void activate(fw89_screen *s, unsigned action) {
	struct options *o = fw89_screen_ctx(s);
	if (action == INSTALL) {
		struct fw89_folder_pick pick = {.title = fw89_tr(keys[action]), .done = file_chosen};
		fw89_file_pick(fw89_screen_app(s), &pick, NULL);
	} else if (action == RESET)
		update(s, fw89_font_reset());
	else {
		o->action = action;
		const char *items[FW89_FONT_SLOTS + 1];
		unsigned n = 0, focus = 0;
		for (unsigned i = action == REMOVE ? 1 : 0; i <= FW89_FONT_SLOTS; i++) {
			if (i && !o->names[i][0])
				continue;
			if (action != REMOVE && fw89_font_selected(action) == i)
				focus = n;
			items[n] = i ? o->names[i] : fw89_tr("fonts.default");
			o->slots[n++] = i;
		}
		fw89_sheet(s, fw89_tr(keys[action]), items, n, focus, chosen);
	}
}

static void dispose(fw89_screen *s) {
	free(fw89_screen_ctx(s));
}
static const struct fw89_screen_def fonts_def = {
        .id = "fonts", .build = build, .activate = activate, .destroy = dispose};
void fonts_push(fw89_app *app) {
	struct options *o = calloc(1, sizeof(*o));
	if (!o || !fw89_screen_push(app, &fonts_def, o)) {
		free(o);
		failed(-ENOMEM);
	}
}
