/* SPDX-License-Identifier: MIT */
/* Settings, Shortcuts (doc/ui/README.md, "Shortcuts"): the speed dial keys (speed.c), the idle
   screen's softkeys and the main menu's places. The menu itself opens the picker for one of its
   places with "change:PLACE". */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/target_pick.h>

#include "shortcuts.h"

#ifdef FW89_SGOLD_FULL
#define SPEED_DIAL 0
#else
#define SPEED_DIAL 1
#endif

static unsigned selected; /* a place */

static bool softkey(unsigned place) {
	return place >= FW89_MENU_PLACES;
}

/* --- The menu's places and the softkeys -------------------------------------------------------- */

static const struct fw89_screen_def idle_def, menu_def;

static bool on_idle(fw89_screen *s) {
	return fw89_screen_ctx(s) == &idle_def;
}

/* The menu's rows leave out *, which is always Other. */
static unsigned place_of(fw89_screen *s, unsigned row) {
	if (on_idle(s))
		return FW89_PLACE_SOFT_LEFT + row;
	return row < FW89_MENU_OTHER ? row : row + 1;
}

static const char *softkey_name(unsigned place) {
	return fw89_tr(place == FW89_PLACE_SOFT_LEFT ? "shortcuts.left" : "shortcuts.right");
}

static const char *const keys[FW89_MENU_PLACES] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#"};

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static struct fw89_target t;
	static struct fw89_target_look look;
	unsigned place = place_of(s, i);
	const char *name = fw89_tr("mainmenu.empty");
	bool any = fw89_menu_get(place, &t);
	if (any) {
		fw89_target_look(&t, &look);
		name = look.name;
		r->icon = look.icon;
		r->app = look.app;
	}
	r->flags = !any || look.missing ? FW89_ROW_DIM : 0;
	if (softkey(place)) {
		r->label = softkey_name(place);
		r->sub = name;
		r->flags |= any && look.data ? FW89_ROW_DATA2 : 0;
	} else {
		r->num = keys[place];
		r->label = name;
		r->flags |= any && look.data ? FW89_ROW_DATA : 0;
	}
}

static void build(fw89_screen *s) {
	bool idle = on_idle(s);
	fw89_title(s, fw89_tr(idle ? "ui.idle_screen" : "mainmenu.name"));
	fw89_list(s, idle ? FW89_PLACES - FW89_PLACE_SOFT_LEFT : FW89_MENU_PLACES - 1,
	        idle ? FW89_ROW_DOUBLE : FW89_ROW_SINGLE, row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const char *failed(unsigned place) {
	return fw89_tr(softkey(place) ? "tools.failed" : "mainmenu.failed");
}

static const char *store(const struct fw89_target *t, void *ctx) {
	(void)ctx;
	return fw89_menu_set(selected, t) ? failed(selected) : NULL;
}

static void change(fw89_app *app) {
	char title[64];
	if (softkey(selected))
		snprintf(title, sizeof(title), "%s", softkey_name(selected));
	else
		snprintf(title, sizeof(title), "%s %s", fw89_tr("speeddial.key"), keys[selected]);
	struct target_pick p = {.title = title, .done = store};
	target_pick(app, &p);
}

static void activate(fw89_screen *s, unsigned i) {
	selected = place_of(s, i);
	change(fw89_screen_app(s));
}

static void changed(fw89_screen *s, int err) {
	if (err)
		fw89_error(failed(selected));
	fw89_screen_rebuild(s);
}

static void reset(fw89_screen *s, bool yes) {
	if (yes)
		changed(s, on_idle(s) ? fw89_softkeys_reset() : fw89_menu_reset());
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
		bool idle = on_idle(s);
		struct fw89_dialog d = {.icon = idle ? FW89_ICON_KEYBOARD : FW89_ICON_SQUARES_FOUR,
		        .title = fw89_tr(idle ? "shortcuts.reset_ask" : "mainmenu.reset_ask"),
		        .text = fw89_tr(idle ? "shortcuts.reset_text" : "mainmenu.reset_text"),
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
	selected = place_of(s, fw89_list_focus(s));
	bool any = fw89_menu_get(selected, &t);
	items[n++] = fw89_tr(any ? "mainmenu.change" : "mainmenu.assign");
	if (any)
		items[n++] = fw89_tr("mainmenu.remove");
	items[n++] = fw89_tr(on_idle(s) ? "shortcuts.reset" : "mainmenu.reset");
	fw89_sheet(s, fw89_tr("ui.options"), items, n, 0, choose);
	return true;
}

static const struct fw89_screen_def idle_def = {
        .id = "idle", .build = build, .key = key, .activate = activate};
static const struct fw89_screen_def menu_def = {
        .id = "layout", .build = build, .key = key, .activate = activate};

/* --- The list --------------------------------------------------------------------------------- */

enum { SPEED, IDLE, MENU };

static void list_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const struct {
		const char *label, *app;
		uint16_t icon;
	} rows[] = {
	        [SPEED] = {"speeddial.name", "speeddial", FW89_ICON_DEVICE_MOBILE},
	        [IDLE] = {"ui.idle_screen", NULL, FW89_ICON_CLOCK},
	        [MENU] = {"mainmenu.name", NULL, FW89_ICON_LIST},
	};
	(void)s;
	i += SPEED_DIAL ? 0 : IDLE;
	r->icon = rows[i].icon;
	r->app = rows[i].app; /* an icon pack's picture */
	r->label = fw89_tr(rows[i].label);
}

static void list_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("shortcuts.name"));
	fw89_list(s, SPEED_DIAL ? 3 : 2, FW89_ROW_SINGLE, list_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void open_row(fw89_app *app, unsigned i) {
#if SPEED_DIAL
	if (i == SPEED) {
		speed_push(app);
		return;
	}
#endif
	const struct fw89_screen_def *def = i == IDLE ? &idle_def : &menu_def;
	fw89_screen_push(app, def, (void *)def);
}

static void list_activate(fw89_screen *s, unsigned i) {
	open_row(fw89_screen_app(s), i + (SPEED_DIAL ? 0 : IDLE));
}

static const struct fw89_screen_def list_def = {
        .id = "shortcuts", .build = list_build, .activate = list_activate};

/* --- The app ---------------------------------------------------------------------------------- */

static int create(fw89_app *app) {
	return fw89_screen_push(app, &list_def, NULL) ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	(void)app;
#if SPEED_DIAL
	speed_free();
#endif
}

/* "idle", "menu" and "speed" are the pages; "change:PLACE" and "speed:DIGIT" open the picker. */
static void open_page(fw89_app *app, const char *arg) {
	if (!strcmp(arg, "idle")) {
		open_row(app, IDLE);
	} else if (!strcmp(arg, "menu")) {
		open_row(app, MENU);
	} else if (!strncmp(arg, "change:", 7)) {
		unsigned place = (unsigned)strtoul(arg + 7, NULL, 10);
		if (place < FW89_PLACES && place != FW89_MENU_OTHER) {
			selected = place;
			change(app);
		}
#if SPEED_DIAL
	} else if (!strcmp(arg, "speed")) {
		open_row(app, SPEED);
	} else if (!strncmp(arg, "speed:", 6) && arg[6] >= '1' && arg[6] <= '9' && !arg[7]) {
		speed_pick(app, arg[6]);
#endif
	}
}

const struct fw89_app_def fw89_app_shortcuts = {.id = "shortcuts",
        .name = "shortcuts.name",
        .icon = FW89_ICON_KEYBOARD,
        .menu_hidden = true,
        .create = create,
        .open = open_page,
        .destroy = destroy};
