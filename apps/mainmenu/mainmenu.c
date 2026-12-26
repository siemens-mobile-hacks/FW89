/* SPDX-License-Identifier: MIT */
/* The main menu's places as a list (Settings, Display, Main menu), and the picker for one of them,
   which the menu itself opens with "change:PLACE" (doc/ui/README.md, "Main menu"). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/target.h>

#include "pick.h"

#define ROWS (FW89_MENU_PLACES - 1)

static const char *const keys[FW89_MENU_PLACES] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#"};
static unsigned selected; /* a place */

/* The rows leave out *, which is always Other. */
static unsigned place_of(unsigned row) {
	return row < FW89_MENU_OTHER ? row : row + 1;
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static struct fw89_target t;
	static struct fw89_target_look look;
	(void)s;
	r->num = keys[place_of(i)];
	if (!fw89_menu_get(place_of(i), &t)) {
		r->label = fw89_tr("mainmenu.empty");
		r->flags = FW89_ROW_DIM;
		return;
	}
	fw89_target_look(&t, &look);
	r->label = look.name;
	r->icon = look.icon;
	r->app = look.app;
	r->flags = (look.data ? FW89_ROW_DATA : 0) | (look.missing ? FW89_ROW_DIM : 0);
}

static void build(fw89_screen *s) {
	fw89_title(s, fw89_tr("mainmenu.name"));
	fw89_list(s, ROWS, FW89_ROW_SINGLE, row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const char *store(const struct fw89_target *t, void *ctx) {
	(void)ctx;
	return fw89_menu_set(selected, t) ? fw89_tr("mainmenu.failed") : NULL;
}

static void change(fw89_app *app) {
	char title[64];
	snprintf(title, sizeof(title), "%s %s", fw89_tr("speeddial.key"), keys[selected]);
	struct target_pick p = {.title = title, .done = store};
	target_pick(app, &p);
}

static void activate(fw89_screen *s, unsigned i) {
	selected = place_of(i);
	change(fw89_screen_app(s));
}

static void changed(fw89_screen *s, int err) {
	if (err)
		fw89_error(fw89_tr("mainmenu.failed"));
	fw89_screen_rebuild(s);
}

static void reset(fw89_screen *s, bool yes) {
	if (yes)
		changed(s, fw89_menu_reset());
}

enum { CHANGE, REMOVE, RESET };

static void choose(fw89_screen *s, int index) {
	static struct fw89_target t;
	if (index < 0)
		return;
	if (index == REMOVE && !fw89_menu_get(selected, &t))
		index = RESET;
	if (index == CHANGE) {
		change(fw89_screen_app(s));
	} else if (index == REMOVE) {
		changed(s, fw89_menu_set(selected, NULL));
	} else {
		struct fw89_dialog d = {.icon = FW89_ICON_SQUARES_FOUR,
		        .title = fw89_tr("mainmenu.reset_ask"),
		        .text = fw89_tr("mainmenu.reset_text"),
		        .left = fw89_tr("mainmenu.reset_ok"),
		        .right = fw89_tr("ui.cancel"),
		        .done = reset};
		fw89_dialog_show(s, &d);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	static struct fw89_target t;
	if (k->type != FW89_KEY_PRESS || k->role != FW89_ROLE_SOFT_LEFT)
		return false;
	const char *items[3];
	unsigned n = 0;
	selected = place_of(fw89_list_focus(s));
	bool any = fw89_menu_get(selected, &t);
	items[n++] = fw89_tr(any ? "mainmenu.change" : "mainmenu.assign");
	if (any)
		items[n++] = fw89_tr("mainmenu.remove");
	items[n++] = fw89_tr("mainmenu.reset");
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, choose);
	return true;
}

static const struct fw89_screen_def def = {
        .id = "layout", .build = build, .key = key, .activate = activate};

static int create(fw89_app *app) {
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

static void open_place(fw89_app *app, const char *arg) {
	if (strncmp(arg, "change:", 7))
		return;
	unsigned place = (unsigned)strtoul(arg + 7, NULL, 10);
	if (place < FW89_MENU_PLACES && place != FW89_MENU_OTHER) {
		selected = place;
		change(app);
	}
}

const struct fw89_app_def fw89_app_mainmenu = {.id = "mainmenu",
        .name = "mainmenu.name",
        .icon = FW89_ICON_LIST,
        .menu_hidden = true,
        .create = create,
        .open = open_place};
