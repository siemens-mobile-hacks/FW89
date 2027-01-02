/* SPDX-License-Identifier: MIT */
/*
 * Settings, Display, Theme (doc/ui/themes.md): the colour schemes with their dark and light
 * variants, installing one from a .7cscheme file, and its details, export and removal. An installed
 * scheme can have any colours, so it is shown for a few seconds and kept only when confirmed.
 */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/theme.h>

#include "settings.h"

#define R_LIGHT 0 /* the first row; the schemes follow */
#define R_FIRST 1

static void show_error(int ret) {
	fw89_error_show(fw89_tr(ret == -EPROTONOSUPPORT             ? "theme.format_version"
	                   : ret == -EFBIG                     ? "theme.too_large"
	                   : ret == -EINVAL || ret == -EBADMSG ? "theme.invalid"
	                   : ret == -ENOSPC                    ? "theme.no_space"
	                                                       : "theme.failed"));
}

static bool pressed(const struct fw89_key *k, enum fw89_key_role role) {
	return k->type == FW89_KEY_PRESS && k->role == role;
}

const char *themes_summary(void) {
	return fw89_color_scheme_name(fw89_color_scheme_current(NULL));
}

/* --- The trial ------------------------------------------------------------------------------ */

/* Another file can be opened during a trial, so there can be more than one such screen. */
struct trial {
	int timer;
	fw89_element left;
	fw89_screen *installer; /* the screen below that installed the scheme, or NULL */
};

static void trial_text(char *buf, size_t len) {
	char n[12];
	snprintf(n, sizeof(n), "%u", fw89_theme_trial_seconds());
	st_subst(buf, len, "theme.countdown", n);
}

static void trial_build(fw89_screen *s) {
	struct trial *t = fw89_screen_data(s);
	char text[96];
	trial_text(text, sizeof(text));
	fw89_screen_set_title(s, fw89_tr("theme.keep"));
	fw89_element root = fw89_screen_set_panel(s, FW89_GAP_M);
	fw89_element card = fw89_panel_add_box(s, root, FW89_ELEMENT_CARD | FW89_ELEMENT_FILL, FW89_GAP_S);
	fw89_panel_add_text(s, card, FW89_ELEMENT_WRAP, FW89_TEXT_BODY, FW89_COLOR_TEXT, fw89_tr("theme.keep_text"));
	t->left = fw89_panel_add_text(s, card, FW89_ELEMENT_WRAP, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, text);
	fw89_screen_set_softkeys(s, fw89_tr("theme.keep_ok"), FW89_ICON_CHECK, fw89_tr("ui.cancel"));
}

/* The installer goes last: it can be the app's only other screen, and it leads back to the app that
   opened the file. */
static void trial_close(fw89_screen *s) {
	fw89_screen *installer = ((struct trial *)fw89_screen_data(s))->installer;
	fw89_screen_pop(s);
	if (installer)
		fw89_screen_pop(installer);
}

/* The trial ends by itself, whatever is in front (fw89_theme_trial()); its screen goes then. */
static void trial_tick(void *ctx) {
	fw89_screen *s = ctx;
	struct trial *t = fw89_screen_data(s);
	char text[96];
	if (!fw89_theme_trial_seconds()) {
		trial_close(s);
		return;
	}
	trial_text(text, sizeof(text));
	fw89_element_set_text(s, t->left, text);
}

static void trial_destroy(fw89_screen *s) {
	struct trial *t = fw89_screen_data(s);
	fw89_timer_stop(t->timer);
	free(t);
}

static bool trial_key(fw89_screen *s, const struct fw89_key *k) {
	if (pressed(k, FW89_KEY_ROLE_SOFT_LEFT) || pressed(k, FW89_KEY_ROLE_CENTER)) {
		int ret = fw89_theme_keep();
		trial_close(s);
		if (ret < 0)
			show_error(ret);
		return true;
	}
	if (pressed(k, FW89_KEY_ROLE_SOFT_RIGHT) || pressed(k, FW89_KEY_ROLE_END)) {
		fw89_theme_cancel();
		trial_close(s);
		return true;
	}
	return false;
}

static const struct fw89_screen_definition trial_def = {
        .id = "theme-keep", .build = trial_build, .key = trial_key, .destroy = trial_destroy};

/* The screen of the trial that has begun. */
static void trial_push(fw89_app *app, fw89_screen *installer) {
	struct trial *t = calloc(1, sizeof(*t));
	if (t)
		t->installer = installer;
	fw89_screen *s = t ? fw89_screen_push(app, &trial_def, t) : NULL;
	if (s)
		t->timer = fw89_timer_start_repeating(app, 500, trial_tick, s);
	else
		free(t);
	if (s && t->timer > 0)
		return;
	fw89_theme_cancel();
	if (s)
		fw89_screen_pop(s);
	show_error(-ENOMEM);
}

static void apply(fw89_app *app, unsigned index, bool light, fw89_screen *installer) {
	bool builtin = fw89_theme_builtin(index);
	int ret = builtin ? fw89_color_scheme_apply(index, light) : fw89_theme_trial(index, light);
	if (ret < 0)
		show_error(ret);
	else if (!builtin)
		trial_push(app, installer);
}

/* The scheme in the variant asked for, or in the one it has. */
static void apply_any(fw89_app *app, unsigned index, bool light, fw89_screen *installer) {
	unsigned modes = fw89_theme_modes(index);
	apply(app, index, modes & (light ? FW89_THEME_LIGHT : FW89_THEME_DARK) ? light : !light,
	        installer);
}

/* --- Details and installing ----------------------------------------------------------------- */

struct details {
	struct fw89_theme_info info;
	char path[512];     /* the file to install; "" for an installed scheme */
	char installed[32]; /* the version it replaces */
};

static void free_ctx(fw89_screen *s) {
	free(fw89_screen_data(s));
}

static void details_build(fw89_screen *s) {
	const struct details *d = fw89_screen_data(s);
	const struct fw89_theme_info *i = &d->info;
	bool both = i->modes == (FW89_THEME_DARK | FW89_THEME_LIGHT);
	int parent = fw89_theme_find(i->parent);
	char modes[64], text[1000] = "";
	snprintf(modes, sizeof(modes), "%s%s%s",
	        i->modes & FW89_THEME_DARK ? fw89_tr("theme.dark") : "", both ? ", " : "",
	        i->modes & FW89_THEME_LIGHT ? fw89_tr("theme.light") : "");
	st_line(text, sizeof(text), NULL, i->name);
	st_line(text, sizeof(text), NULL, i->description);
	st_line(text, sizeof(text), "theme.author", i->author);
	st_line(text, sizeof(text), "theme.version", i->version);
	st_line(text, sizeof(text), "theme.installed", d->installed);
	st_line(text, sizeof(text), "theme.licence", i->licence);
	st_line(text, sizeof(text), "theme.variants", modes);
	st_line(text, sizeof(text), "theme.base",
	        parent < 0 ? "" : fw89_color_scheme_name((unsigned)parent));
	st_line(text, sizeof(text), "theme.id", i->id);
	if (i->low_contrast)
		st_line(text, sizeof(text), NULL, fw89_tr("theme.low_contrast"));
	if (i->unknown)
		st_line(text, sizeof(text), NULL, fw89_tr("theme.unknown_tokens"));
	fw89_screen_set_title(s, fw89_tr(d->path[0] ? "theme.install_title" : "theme.info"));
	fw89_textview(s, text);
	if (d->path[0])
		fw89_screen_set_softkeys(s, fw89_tr(d->installed[0] ? "theme.replace" : "theme.install"),
		        FW89_ICON_CHECK, fw89_tr("ui.cancel"));
	else
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static bool install_key(fw89_screen *s, const struct fw89_key *k) {
	if (!pressed(k, FW89_KEY_ROLE_SOFT_LEFT) && !pressed(k, FW89_KEY_ROLE_CENTER))
		return false;
	struct details *d = fw89_screen_data(s);
	fw89_app *app = fw89_screen_app(s);
	/* Opened during this scheme's trial, whose screen is still there. */
	bool on_trial = fw89_theme_trial_seconds() &&
	                !strcmp(fw89_color_scheme_id(fw89_color_scheme_current(NULL)), d->info.id);
	int ret = fw89_theme_install(d->path);
	int index = ret < 0 ? ret : fw89_theme_find(d->info.id);
	if (index >= 0 && !on_trial) {
		bool light;
		if (fw89_color_scheme_current(&light) == (unsigned)index)
			trial_push(app, s); /* a new version of the scheme in use */
		else
			apply_any(app, (unsigned)index, light, s);
		return true;
	}
	fw89_screen_pop(s);
	if (index < 0)
		show_error(index);
	else
		fw89_toast_show(fw89_tr("theme.replaced"), FW89_ICON_CHECK_CIRCLE);
	return true;
}

static const struct fw89_screen_definition info_def = {
        .id = "theme-info", .build = details_build, .destroy = free_ctx};
static const struct fw89_screen_definition install_def = {
        .id = "theme-install", .build = details_build, .key = install_key, .destroy = free_ctx};

void themes_import(fw89_app *app, const char *path) {
	struct details *d = calloc(1, sizeof(*d));
	int ret = d ? fw89_theme_file_info(path, &d->info) : -ENOMEM;
	if (ret == 0) {
		struct fw89_theme_info old;
		int index = fw89_theme_find(d->info.id);
		snprintf(d->path, sizeof(d->path), "%s", path);
		if (index >= 0)
			snprintf(d->installed, sizeof(d->installed), "%s",
			        fw89_theme_info((unsigned)index, &old) < 0 ? "?" : old.version);
		if (!fw89_screen_push(app, &install_def, d))
			ret = -ENOMEM;
	}
	if (ret < 0) {
		free(d);
		show_error(ret);
	}
}

static void show_info(fw89_app *app, unsigned index) {
	struct details *d = calloc(1, sizeof(*d));
	int ret = d ? fw89_theme_info(index, &d->info) : -ENOMEM;
	if (ret == 0 && !fw89_screen_push(app, &info_def, d))
		ret = -ENOMEM;
	if (ret < 0) {
		free(d);
		show_error(ret);
	}
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)ctx;
	char file[512];
	fw89_app *app = fw89_screen_app(s);
	snprintf(file, sizeof(file), "%s", path);
	/* The picker is closed here, as the next screen goes in its place. */
	fw89_screen_pop(s);
	themes_import(app, file);
	return false;
}

static bool folder_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	char file[512];
	int index = fw89_theme_find(ctx);
	int ret = index < 0 ? index : fw89_theme_export((unsigned)index, path, file, sizeof(file));
	if (ret < 0) {
		show_error(ret);
		return false;
	}
	char where[512], text[560];
	fw89_folder_display(where, sizeof(where), file);
	fw89_toast_show(st_subst(text, sizeof(text), "theme.exported", where), FW89_ICON_CHECK_CIRCLE);
	return true;
}

/* --- The list ------------------------------------------------------------------------------- */

/* The scheme an option of the list is for: the list can change while it is asked. */
static char chosen_id[FW89_THEME_ID_MAX];

static bool other_variant(unsigned index, bool light) {
	return fw89_theme_modes(index) & (light ? FW89_THEME_DARK : FW89_THEME_LIGHT);
}

static void themes_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	bool light;
	unsigned selected = fw89_color_scheme_current(&light);
	if (i == R_LIGHT) {
		r->label = fw89_tr("theme.light_variant");
		r->tail = FW89_ROW_TAIL_TOGGLE;
		r->on = light;
		if (!other_variant(selected, light))
			r->dimmed = true;
		return;
	}
	i -= R_FIRST;
	r->label = fw89_color_scheme_name(i);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = i == selected;
	if (!fw89_theme_builtin(i))
		r->label_scrolls = true;
}

static void themes_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("theme.title"));
	fw89_screen_set_list(s, R_FIRST + fw89_color_scheme_count(), FW89_ROW_SINGLE, themes_row,
	        R_FIRST + fw89_color_scheme_current(NULL));
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void themes_activate(fw89_screen *s, unsigned row) {
	bool light;
	unsigned selected = fw89_color_scheme_current(&light);
	fw89_app *app = fw89_screen_app(s);
	if (row != R_LIGHT)
		apply_any(app, row - R_FIRST, light, NULL);
	else if (other_variant(selected, light))
		apply(app, selected, !light, NULL);
	else
		fw89_toast_show(fw89_tr("theme.one_variant"), FW89_ICON_INFO);
}

static void delete_done(fw89_screen *s, bool yes) {
	int index = yes ? fw89_theme_find(chosen_id) : -1;
	if (index < 0)
		return;
	int ret = fw89_theme_delete((unsigned)index);
	fw89_screen_rebuild(s);
	if (ret < 0)
		show_error(ret);
}

enum {
	O_INSTALL,
	O_INFO,
	O_EXPORT,
	O_DELETE,
	O_COUNT
};

static void option_chosen(fw89_screen *s, int option) {
	fw89_app *app = fw89_screen_app(s);
	int index = option > O_INSTALL ? fw89_theme_find(chosen_id) : 0;
	if (option < 0 || index < 0)
		return;
	struct fw89_folder_picker pick = {.title = fw89_tr("theme.install_title"), .chosen = file_chosen};
	switch (option) {
		case O_INSTALL:
			fw89_file_pick(app, &pick, NULL);
			break;
		case O_INFO:
			show_info(app, (unsigned)index);
			break;
		case O_EXPORT:
			pick.title = fw89_tr("theme.export");
			pick.can_create_folder = true;
			pick.chosen = folder_chosen;
			fw89_folder_picker_push(app, &pick, chosen_id);
			break;
		default: {
			struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
			        .tone = FW89_DIALOG_DANGER,
			        .title = fw89_tr("theme.delete_ask"),
			        .subject = fw89_color_scheme_name((unsigned)index),
			        .accept_label = fw89_tr("theme.delete"),
			        .dismiss_label = fw89_tr("ui.cancel"),
			        .answered = delete_done};
			fw89_dialog_show(s, &d);
			break;
		}
	}
}

static bool themes_key(fw89_screen *s, const struct fw89_key *k) {
	if (!pressed(k, FW89_KEY_ROLE_SOFT_LEFT))
		return false;
	unsigned row = fw89_list_focused_row(s);
	bool installed = row != R_LIGHT && !fw89_theme_builtin(row - R_FIRST);
	const char *items[O_COUNT] = {fw89_tr("theme.install_file"), fw89_tr("theme.info"),
	        fw89_tr("theme.export"), fw89_tr("theme.delete")};
	if (installed)
		snprintf(chosen_id, sizeof(chosen_id), "%s", fw89_color_scheme_id(row - R_FIRST));
	fw89_sheet(
	        s, fw89_tr("ui.options"), items, installed ? O_COUNT : O_INSTALL + 1, 0, option_chosen);
	return true;
}

static const struct fw89_screen_definition themes_def = {
        .id = "theme", .build = themes_build, .key = themes_key, .row_chosen = themes_activate};

void themes_push(fw89_app *app) {
	fw89_screen_push(app, &themes_def, NULL);
}
