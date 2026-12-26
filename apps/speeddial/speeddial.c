/* SPDX-License-Identifier: MIT */
/* What the digits 1 to 9 do when they are held on the idle screen (doc/ui/README.md, "Speed
   dial"). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include <fw89/fw89.h>
#include <fw89/system/speed.h>
#include <fw89/system/target_pick.h>

#define KEYS 9

struct key {
	struct fw89_target target;
	struct fw89_target_look look;
};

static struct key *keys; /* while the app runs */
static unsigned selected;
static bool from_idle; /* the picker was opened by a held digit */

static const char *number_of(unsigned i) {
	return fw89_target_is(keys[i].target.id, FW89_TARGET_NUMBER);
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static const char *const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
	const struct key *k = &keys[i];
	(void)s;
	r->num = digits[i];
	r->tail = FW89_TAIL_NEXT;
	if (!k->target.id[0]) {
		r->label = fw89_tr("speeddial.empty");
		return;
	}
	r->label = k->look.name;
	r->icon = k->look.icon;
	r->app = k->look.app;
	r->flags = (k->look.data ? FW89_ROW_DATA : 0) | (k->look.missing ? FW89_ROW_DIM : 0);
}

static void build(fw89_screen *s) {
	for (unsigned i = 0; i < KEYS; i++)
		fw89_target_look(&keys[i].target, &keys[i].look);
	fw89_title(s, fw89_tr("speeddial.name"));
	fw89_list(s, KEYS, FW89_ROW_SINGLE, row, selected);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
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
		fw89_toast(text, FW89_ICON_CHECK);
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

static bool typed(fw89_screen *s, const char *number, const char **why) {
	static struct fw89_target t;
	(void)s;
	snprintf(t.id, sizeof(t.id), FW89_TARGET_NUMBER "%s", number);
	*why = store(&t, NULL);
	return !*why;
}

static void edit(fw89_screen *s) {
	struct fw89_editor_def ed = {.title = title(),
	        .text = number_of(selected),
	        .max = FW89_NUMBER_MAX,
	        .done = typed};
	fw89_number_push(fw89_screen_app(s), &ed, NULL);
}

static void clear(fw89_screen *s, bool yes) {
	if (!yes)
		return;
	if (speed_write(selected + 1, NULL)) {
		fw89_error(fw89_tr("tools.failed"));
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
		struct fw89_dialog d = {.title = fw89_tr("speeddial.clear"),
		        .name = keys[selected].look.name,
		        .left = fw89_tr("ui.clear"),
		        .right = fw89_tr("ui.cancel"),
		        .done = clear};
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

static const struct fw89_screen_def def = {.id = "speed", .build = build, .activate = activate};

static int create(fw89_app *app) {
	selected = 0;
	from_idle = false;
	keys = calloc(KEYS, sizeof(*keys));
	if (!keys)
		return -ENOMEM;
	for (unsigned i = 0; i < KEYS; i++)
		speed_read(i + 1, &keys[i].target);
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}

static void destroy(fw89_app *app) {
	(void)app;
	free(keys);
	keys = NULL;
}

/* A digit: the picker for its key. */
static void open_key(fw89_app *app, const char *arg) {
	if (*arg >= '1' && *arg <= '9' && !arg[1]) {
		selected = (unsigned)(*arg - '1');
		from_idle = true;
		change(app);
	}
}

const struct fw89_app_def fw89_app_speeddial = {.id = "speeddial",
        .name = "speeddial.name",
        .icon = FW89_ICON_DEVICE_MOBILE,
        .create = create,
        .open = open_key,
        .destroy = destroy};
