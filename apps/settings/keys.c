/* SPDX-License-Identifier: MIT */
/* Settings, Keys (doc/ui/README.md, "Keys"): what a press and a hold of each key of the phone does. */
#include <stdio.h>
#include <string.h>

#include <fw89/system/keys.h>
#include <fw89/system/target_pick.h>

#include "settings.h"

#define KEYS_MAX 12

/* A key's press or hold, as a screen's context. */
static void *pack(int role, bool hold) {
	return (void *)(uintptr_t)((unsigned)role * 2 + hold);
}

static int role_of(fw89_screen *s) {
	return (int)((uintptr_t)fw89_screen_ctx(s) / 2);
}

static bool hold_of(fw89_screen *s) {
	return (uintptr_t)fw89_screen_ctx(s) & 1;
}

/* --- Choosing an action ----------------------------------------------------------------------- */

static const char *store(const struct fw89_target *t, void *ctx) {
	uintptr_t at = (uintptr_t)ctx;
	return fw89_keys_set((int)(at / 2), at & 1, t) ? fw89_tr("keys.failed") : NULL;
}

static void action_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	const struct fw89_key_action *a = fw89_keys_action_at(i);
	r->label = a ? a->name : "";
	r->tail = FW89_TAIL_RADIO;
	r->on = i == fw89_keys_action(role_of(s), hold_of(s));
}

static void action_build(fw89_screen *s) {
	char title[96];
	unsigned n = 0;
	while (fw89_keys_action_at(n))
		n++;
	st_subst(title, sizeof(title), hold_of(s) ? "keys.hold_of" : "keys.press_of",
	        fw89_keys_name(role_of(s)));
	fw89_title(s, title);
	fw89_list(s, n, FW89_ROW_SINGLE, action_row, fw89_keys_action(role_of(s), hold_of(s)));
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void action_activate(fw89_screen *s, unsigned i) {
	static struct fw89_target t;
	const struct fw89_key_action *a = fw89_keys_action_at(i);
	if (!a)
		return;
	struct target_pick p = {.title = a->name, .done = store, .ctx = fw89_screen_ctx(s)};
	p.only = !strcmp(a->id, FW89_TARGET_APP)      ? TARGET_PICK_APP
	         : !strcmp(a->id, FW89_TARGET_PAGE)   ? TARGET_PICK_PAGE
	         : !strcmp(a->id, FW89_TARGET_NUMBER) ? TARGET_PICK_NUMBER
	                                              : TARGET_PICK_ANY;
	if (p.only != TARGET_PICK_ANY) {
		target_pick(fw89_screen_app(s), &p);
		return;
	}
	snprintf(t.id, sizeof(t.id), "%s", a->id);
	t.name[0] = 0;
	const char *error = store(&t, fw89_screen_ctx(s));
	if (error)
		fw89_error(error);
	fw89_screen_rebuild(s);
}

static const struct fw89_screen_def action_def = {
        .id = "key-action", .build = action_build, .activate = action_activate};

/* --- A key ------------------------------------------------------------------------------------ */

static const char *note(int role) {
	if (role != FW89_ROLE_END)
		return fw89_keys_has_press(role) ? NULL : fw89_tr("keys.soft_note");
	int w = fw89_ui_size(FW89_SIZE_SCREEN_W), h = fw89_ui_size(FW89_SIZE_SCREEN_H);
	return fw89_tr(w >= 200  ? "keys.end_note"
	               : h > 150 ? "keys.end_note_short"
	                         : "keys.end_note_square");
}

static void key_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char text[2][FW89_TARGET_NAME_MAX + 32];
	int role = role_of(s);
	i += !fw89_keys_has_press(role);
	if (i > 1) {
		r->kind = FW89_ROW_NOTE;
		r->label = note(role);
		return;
	}
	r->kind = FW89_ROW_DOUBLE;
	r->icon = i ? FW89_ICON_KEY_HOLD : FW89_ICON_KEY_PRESS;
	r->label = fw89_tr(i ? "keys.hold" : "keys.press");
	r->flags = fw89_keys_text(role, i, text[i], sizeof(text[i])) ? 0 : FW89_ROW_DIM2;
	r->sub = text[i];
}

static void key_build(fw89_screen *s) {
	int role = role_of(s);
	fw89_title(s, fw89_keys_name(role));
	fw89_list(s, 1u + fw89_keys_has_press(role) + (note(role) != NULL), -1, key_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void key_activate(fw89_screen *s, unsigned i) {
	int role = role_of(s);
	fw89_screen_push(
	        fw89_screen_app(s), &action_def, pack(role, i + !fw89_keys_has_press(role)));
}

static const struct fw89_screen_def key_def = {
        .id = "key", .build = key_build, .activate = key_activate};

/* --- The keys --------------------------------------------------------------------------------- */

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	/* The rows of one build must not share a text. */
	static char text[KEYS_MAX][2][FW89_TARGET_NAME_MAX + 32];
	int role = fw89_keys_at(i);
	(void)s;
	if (role == FW89_ROLE_NONE || i >= KEYS_MAX) {
		r->label = fw89_tr("keys.reset");
		return;
	}
	r->kind = FW89_ROW_KEY;
	r->label = fw89_keys_name(role);
	if (fw89_keys_has_press(role)) {
		r->sub = text[i][0];
		if (!fw89_keys_text(role, false, text[i][0], sizeof(text[i][0])))
			r->flags |= FW89_ROW_DIM2;
	}
	r->value = text[i][1];
	if (!fw89_keys_text(role, true, text[i][1], sizeof(text[i][1])))
		r->flags |= FW89_ROW_DIM3;
}

static void build(fw89_screen *s) {
	unsigned n = 0;
	while (fw89_keys_at(n) != FW89_ROLE_NONE)
		n++;
	fw89_title(s, fw89_tr("keys.name"));
	fw89_list(s, n + 1, -1, row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void reset(fw89_screen *s, bool yes) {
	if (yes && fw89_keys_reset())
		fw89_error(fw89_tr("keys.failed"));
	fw89_screen_rebuild(s);
}

static void activate(fw89_screen *s, unsigned i) {
	int role = fw89_keys_at(i);
	if (role != FW89_ROLE_NONE) {
		fw89_screen_push(fw89_screen_app(s), &key_def, pack(role, false));
		return;
	}
	struct fw89_dialog d = {.icon = FW89_ICON_KEYBOARD,
	        .title = fw89_tr("keys.reset_ask"),
	        .text = fw89_tr("keys.reset_text"),
	        .left = fw89_tr("mainmenu.reset_ok"),
	        .right = fw89_tr("ui.cancel"),
	        .done = reset};
	fw89_dialog_show(s, &d);
}

static const struct fw89_screen_def keys_def = {.id = "keys", .build = build, .activate = activate};

void keys_push(fw89_app *app) {
	fw89_screen_push(app, &keys_def, NULL);
}
