/* SPDX-License-Identifier: MIT */
/*
 * Settings, Display, Icons (doc/ui/icon-packs.md): the icon pack in use for the apps, the system's
 * icons and the status bar, installing one from a .7cicons file, and its details, export and
 * removal.
 */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/icon_packs.h>

#include "settings.h"

#define STEP_MS 150 /* of installing, before the screen is drawn again */

static const char *const group_names[FW89_ICON_GROUPS] = {
        "icons.apps", "icons.system", "icons.status"};

static void show_error(int ret) {
	fw89_error_show(fw89_tr(ret == -EPROTONOSUPPORT             ? "icons.format_version"
	                   : ret == -EFBIG                     ? "icons.too_large"
	                   : ret == -EINVAL || ret == -EBADMSG ? "icons.invalid"
	                   : ret == -ENOENT || ret == -ELOOP   ? "icons.no_fallback"
	                   : ret == -EEXIST                    ? "icons.other_group"
	                   : ret == -EPERM                     ? "icons.in_image"
	                   : ret == -ENOSPC                    ? "icons.no_space"
	                                                       : "icons.failed"));
}

static bool pressed(const struct fw89_key *k, enum fw89_key_role role) {
	return k->type == FW89_KEY_PRESS && k->role == role;
}

static bool installed; /* a pack: the list shows it when it is built next */

static const char *selected_name(enum fw89_icon_group group) {
	const char *id = fw89_icon_pack_selected(group);
	for (unsigned i = 0; id[0] && i < fw89_icon_pack_count(group); i++)
		if (!strcmp(fw89_icon_pack_id(group, i), id))
			return fw89_icon_pack_name(group, i);
	return "FW89";
}

/* --- Details and installing ----------------------------------------------------------------- */

struct details {
	struct fw89_icon_pack_info info;
	char path[512];                    /* the file to install; "" for an installed pack */
	char installed[32];                /* the version it replaces */
	struct fw89_icon_install *install; /* while it runs */
	int timer;
};

static void details_build(fw89_screen *s) {
	const struct details *d = fw89_screen_data(s);
	const struct fw89_icon_pack_info *i = &d->info;
	char text[900] = "", count[12];
	snprintf(count, sizeof(count), "%u", i->images);
	st_line(text, sizeof(text), NULL, i->name);
	st_line(text, sizeof(text), "icons.group", fw89_tr(group_names[i->group]));
	st_line(text, sizeof(text), "theme.author", i->author);
	st_line(text, sizeof(text), "theme.version", i->version);
	st_line(text, sizeof(text), "theme.installed", d->installed);
	st_line(text, sizeof(text), "theme.licence", i->licence);
	st_line(text, sizeof(text), "icons.pictures", count);
	st_line(text, sizeof(text), "icons.needs", i->fallback);
	st_line(text, sizeof(text), "theme.id", i->id);
	fw89_screen_set_title(s, fw89_tr(d->path[0] ? "icons.install_title" : "theme.info"));
	fw89_textview(s, text);
	if (d->path[0])
		fw89_screen_set_softkeys(s, fw89_tr(d->installed[0] ? "theme.replace" : "theme.install"),
		        FW89_ICON_CHECK, fw89_tr("ui.cancel"));
	else
		fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void install_end(struct details *d) {
	fw89_timer_stop(d->timer);
	d->timer = 0;
	fw89_icon_install_close(d->install);
	d->install = NULL;
}

static void install_cancelled(fw89_screen *s) {
	install_end(fw89_screen_data(s));
}

static void install_step(void *ctx) {
	fw89_screen *s = ctx;
	struct details *d = fw89_screen_data(s);
	uint32_t start = fw89_uptime_ms();
	int done;
	do
		done = fw89_icon_install_step(d->install);
	while (done >= 0 && done < 1000 && fw89_uptime_ms() - start < STEP_MS);
	if (done >= 0 && done < 1000) {
		fw89_progress_update(s, d->info.name, NULL, (unsigned)done / 10, NULL);
		return;
	}
	install_end(d);
	fw89_progress_dialog_close(s);
	installed = done > 0;
	if (done > 0)
		done = fw89_icon_pack_select(d->info.group, d->info.id);
	if (done < 0) {
		show_error(done);
		return;
	}
	fw89_screen_pop(s);
	fw89_toast_show(fw89_tr("icons.done"), FW89_ICON_CHECK_CIRCLE);
}

static bool install_key(fw89_screen *s, const struct fw89_key *k) {
	struct details *d = fw89_screen_data(s);
	if (d->install || (!pressed(k, FW89_KEY_ROLE_SOFT_LEFT) && !pressed(k, FW89_KEY_ROLE_CENTER)))
		return false;
	int ret = fw89_icon_install_open(d->path, &d->install);
	if (!ret && (d->timer = fw89_timer_start_repeating(fw89_screen_app(s), 1, install_step, s)) < 0)
		ret = -ENOMEM;
	if (ret) {
		install_end(d);
		show_error(ret);
		return true;
	}
	fw89_progress_dialog_show(s, FW89_ICON_IMAGES, fw89_tr("icons.install_title"), install_cancelled);
	fw89_progress_update(s, d->info.name, NULL, 0, NULL);
	return true;
}

static void details_destroy(fw89_screen *s) {
	struct details *d = fw89_screen_data(s);
	install_end(d);
	free(d);
}

static const struct fw89_screen_definition info_def = {
        .id = "icon-pack-info", .build = details_build, .destroy = details_destroy};
static const struct fw89_screen_definition install_def = {.id = "icon-pack-install",
        .build = details_build,
        .key = install_key,
        .destroy = details_destroy};

static void push_details(fw89_app *app, const char *path, const char *id) {
	struct details *d = calloc(1, sizeof(*d));
	int ret = !d     ? -ENOMEM
	          : path ? fw89_icon_pack_file_info(path, &d->info)
	                 : fw89_icon_pack_info(id, &d->info);
	if (!ret && path) {
		struct fw89_icon_pack_info old;
		snprintf(d->path, sizeof(d->path), "%s", path);
		if (!fw89_icon_pack_info(d->info.id, &old))
			strcpy(d->installed, old.version);
	}
	if (!ret && !fw89_screen_push(app, path ? &install_def : &info_def, d))
		ret = -ENOMEM;
	if (ret) {
		free(d);
		show_error(ret);
	}
}

void icon_packs_import(fw89_app *app, const char *path) {
	push_details(app, path, NULL);
}

static bool file_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)ctx;
	char file[512];
	fw89_app *app = fw89_screen_app(s);
	snprintf(file, sizeof(file), "%s", path);
	/* The picker is closed here, as the next screen goes in its place. */
	fw89_screen_pop(s);
	icon_packs_import(app, file);
	return false;
}

static bool folder_chosen(fw89_screen *s, const char *path, void *ctx) {
	(void)s;
	char file[512];
	int ret = fw89_icon_pack_export(ctx, path, file, sizeof(file));
	if (ret < 0) {
		show_error(ret);
		return false;
	}
	char where[512], text[560];
	fw89_folder_display(where, sizeof(where), file);
	fw89_toast_show(st_subst(text, sizeof(text), "theme.exported", where), FW89_ICON_CHECK_CIRCLE);
	return true;
}

/* --- The packs of a group ------------------------------------------------------------------- */

/* The pack an option of the list is for: the list can change while it is asked. */
static char chosen_id[FW89_ICON_PACK_ID_MAX], chosen_name[96];

static enum fw89_icon_group group_of(fw89_screen *s) {
	return (enum fw89_icon_group)(uintptr_t)fw89_screen_data(s);
}

/* Row 0 is FW89's own icons. */
static const char *row_id(fw89_screen *s, unsigned row) {
	const char *id = row ? fw89_icon_pack_id(group_of(s), row - 1) : "";
	return id ? id : "";
}

static void packs_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	r->label = i ? fw89_icon_pack_name(group_of(s), i - 1) : "FW89";
	r->label_scrolls = i;
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = !strcmp(row_id(s, i), fw89_icon_pack_selected(group_of(s)));
}

static void packs_build(fw89_screen *s) {
	unsigned n = 1 + fw89_icon_pack_count(group_of(s)), focus = 0;
	for (unsigned i = 0; i < n; i++)
		if (!strcmp(row_id(s, i), fw89_icon_pack_selected(group_of(s))))
			focus = i;
	fw89_screen_set_title(s, fw89_tr(group_names[group_of(s)]));
	fw89_screen_set_list(s, n, FW89_ROW_SINGLE, packs_row, focus);
	if (installed)
		fw89_list_set_focused_row(s, focus);
	installed = false;
	fw89_icon_pack_preview(s, group_of(s), row_id);
	fw89_screen_set_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void packs_activate(fw89_screen *s, unsigned row) {
	int ret = fw89_icon_pack_select(group_of(s), row_id(s, row));
	if (ret)
		show_error(ret);
}

static void delete_done(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	int ret = fw89_icon_pack_delete(chosen_id);
	fw89_screen_rebuild(s);
	if (ret)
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
	struct fw89_folder_picker pick = {.title = fw89_tr("icons.install_title"), .chosen = file_chosen};
	switch (option) {
		case O_INSTALL:
			fw89_file_pick(app, &pick, NULL);
			break;
		case O_INFO:
			push_details(app, NULL, chosen_id);
			break;
		case O_EXPORT:
			pick.title = fw89_tr("theme.export");
			pick.can_create_folder = true;
			pick.chosen = folder_chosen;
			fw89_folder_picker_push(app, &pick, chosen_id);
			break;
		case O_DELETE: {
			struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
			        .tone = FW89_DIALOG_DANGER,
			        .title = fw89_tr("icons.delete_ask"),
			        .subject = chosen_name,
			        .accept_label = fw89_tr("theme.delete"),
			        .dismiss_label = fw89_tr("ui.cancel"),
			        .answered = delete_done};
			fw89_dialog_show(s, &d);
			break;
		}
		default:
			break;
	}
}

static bool packs_key(fw89_screen *s, const struct fw89_key *k) {
	if (!pressed(k, FW89_KEY_ROLE_SOFT_LEFT))
		return false;
	unsigned row = fw89_list_focused_row(s);
	const char *items[O_COUNT] = {fw89_tr("theme.install_file"), fw89_tr("theme.info"),
	        fw89_tr("theme.export"), fw89_tr("theme.delete")};
	if (row) {
		snprintf(chosen_id, sizeof(chosen_id), "%s", row_id(s, row));
		snprintf(chosen_name, sizeof(chosen_name), "%s", fw89_icon_pack_name(group_of(s), row - 1));
	}
	unsigned count = !row ? O_INSTALL + 1 : fw89_icon_pack_in_image(chosen_id) ? O_DELETE : O_COUNT;
	fw89_sheet(s, fw89_tr("ui.options"), items, count, 0, option_chosen);
	return true;
}

static const struct fw89_screen_definition packs_def = {
        .id = "icon-packs", .build = packs_build, .key = packs_key, .row_chosen = packs_activate};

/* --- The groups ----------------------------------------------------------------------------- */

static void groups_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	r->label = fw89_tr(group_names[i]);
	r->second_line = selected_name((enum fw89_icon_group)i);
	r->second_line_scrolls = true;
	r->tail = FW89_ROW_TAIL_ARROW;
}

static void groups_build(fw89_screen *s) {
	fw89_screen_set_title(s, fw89_tr("icons.title"));
	fw89_screen_set_list(s, FW89_ICON_GROUPS, FW89_ROW_DOUBLE, groups_row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

void icon_packs_group_push(fw89_app *app, enum fw89_icon_group group) {
	fw89_screen_push(app, &packs_def, (void *)(uintptr_t)group);
}

static void groups_activate(fw89_screen *s, unsigned row) {
	icon_packs_group_push(fw89_screen_app(s), (enum fw89_icon_group)row);
}

static const struct fw89_screen_definition groups_def = {
        .id = "icons", .build = groups_build, .row_chosen = groups_activate};

void icon_packs_push(fw89_app *app) {
	fw89_screen_push(app, &groups_def, NULL);
}
