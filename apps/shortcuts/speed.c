/* SPDX-License-Identifier: MIT */
/* What the digits 1 to 9 do when they are held on the idle screen (doc/ui/README.md, "Speed
   dial"). */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include <fw89/system/speed.h>
#include <fw89/system/target_pick.h>

#include "shortcuts.h"

#define KEYS 9

struct key {
	struct fw89_target target;
	struct fw89_target_look look;
};

static struct key *keys; /* from their first use until the app closes */
static unsigned selected;
static bool from_idle; /* the picker was opened by a held digit */

static const char *number_of(unsigned i) {
	return fw89_target_is(keys[i].target.id, FW89_TARGET_NUMBER);
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
	const struct key *k = &keys[i];
	(void)s;
	r->number = digits[i];
	r->tail = FW89_ROW_TAIL_ARROW;
	if (!k->target.id[0]) {
		r->label = fw89_tr("speeddial.empty");
		return;
	}
	r->label = k->look.name;
	r->icon = k->look.icon;
	r->app_id = k->look.app;
	r->label_scrolls = k->look.data;
	r->dimmed = k->look.missing;
}

static void build(fw89_screen *s) {
	for (unsigned i = 0; i < KEYS; i++)
		fw89_target_look(&keys[i].target, &keys[i].look);
	fw89_screen_set_title(s, fw89_tr("speeddial.name"));
	fw89_screen_set_list(s, KEYS, FW89_ROW_SINGLE, row, 0);
	fw89_list_enable_digit_shortcuts(s);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static const char *title(void) {
	static char text[64];
	snprintf(text, sizeof(text), "%s %u", fw89_tr("speeddial.key"), selected + 1);
	return text;
}

static const char *store(const struct fw89_target *t, void *ctx) {
	(void)ctx;
	int err = speed_write(selected + 1, t);
	if (err)
		return fw89_tr(err == -EINVAL ? "speeddial.invalid" : "tools.failed");
	keys[selected].target = *t;
	if (from_idle) {
		static char text[FW89_TARGET_NAME_MAX + 4];
		fw89_target_look(t, &keys[selected].look);
		snprintf(text, sizeof(text), "%u: %s", selected + 1, keys[selected].look.name);
		fw89_toast_show(text, FW89_ICON_CHECK);
	}
	return NULL;
}

static void change(fw89_app *app) {
	struct target_pick p = {.title = title(),
	        .numbers = true,
	        .number = number_of(selected),
	        .done = store};
	target_pick(app, &p);
}

static bool typed(fw89_screen *s, const char *number, const char **why, void *context) {
	(void)context;
	static struct fw89_target t;
	(void)s;
	snprintf(t.id, sizeof(t.id), FW89_TARGET_NUMBER "%s", number);
	*why = store(&t, NULL);
	return !*why;
}

static void edit(fw89_screen *s) {
	struct fw89_editor_definition ed = {.title = title(),
	        .text = number_of(selected),
	        .max_characters = FW89_PHONE_NUMBER_MAX,
	        .done = typed};
	fw89_number_push(fw89_screen_app(s), &ed, NULL);
}

static void clear(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	if (speed_write(selected + 1, NULL)) {
		fw89_error_show(fw89_tr("tools.failed"));
		return;
	}
	keys[selected].target = (struct fw89_target){0};
	fw89_screen_rebuild(s);
}

enum { EDIT, CHANGE, CLEAR };

static void choose(fw89_screen *s, int index) {
	if (index < 0)
		return;
	if (!number_of(selected))
		index++;
	if (index == EDIT) {
		edit(s);
	} else if (index == CHANGE) {
		change(fw89_screen_app(s));
	} else {
		struct fw89_dialog d = {.icon = FW89_ICON_TRASH,
		        .tone = FW89_DIALOG_DANGER,
		        .title = fw89_tr("speeddial.clear"),
		        .subject = keys[selected].look.name,
		        .accept_label = fw89_tr("ui.clear"),
		        .dismiss_label = fw89_tr("ui.cancel"),
		        .answered = clear};
		fw89_dialog_show(s, &d);
	}
}

static void activate(fw89_screen *s, unsigned i) {
	selected = i;
	from_idle = false;
	if (!keys[i].target.id[0]) {
		change(fw89_screen_app(s));
		return;
	}
	const char *options[] = {fw89_tr("tools.edit"), fw89_tr("mainmenu.change"), fw89_tr("ui.clear")};
	unsigned first = number_of(i) ? EDIT : CHANGE;
	fw89_sheet(s, keys[i].look.name, options + first, 3 - first, 0, choose);
}

static const struct fw89_screen_definition def = {.id = "speed", .build = build, .row_chosen = activate};

static bool load(void) {
	if (!keys)
		keys = calloc(KEYS, sizeof(*keys));
	for (unsigned i = 0; keys && i < KEYS; i++)
		speed_read(i + 1, &keys[i].target);
	return keys != NULL;
}

void speed_open(fw89_app *app) {
	if (!load() || !fw89_screen_replace_root(app, &def, NULL))
		fw89_error_show(fw89_tr("ui.no_memory"));
}

void speed_pick(fw89_app *app, char digit) {
	if (!load()) {
		fw89_error_show(fw89_tr("ui.no_memory"));
		return;
	}
	selected = (unsigned)(digit - '1');
	from_idle = true;
	change(app);
}

void speed_free(void) {
	free(keys);
	keys = NULL;
}
