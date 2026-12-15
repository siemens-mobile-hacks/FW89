/* SPDX-License-Identifier: MIT */
/*
 * The multi-tap editor screen (doc/ui/README.md, "Multi-tap editor"; the mockups' .ed): the
 * field with the pending letter and the cursor (ui/widgets/mtline.c), the alphabet and length
 * line, and below them the candidate strip while a letter is pending or the key hints otherwise.
 * The text logic is in ui/textinput/multitap.c.
 */
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include "ui/core.h"

struct ui_editor {
	struct mt m;
	bool (*done)(fw89_screen *s, const char *text, const char **why);
	int (*count)(const char *, unsigned *, unsigned *);
	char *title, *ext;
	unsigned ext_len;
	bool opened_empty; /* the left softkey cancels while the field is empty */
	struct ui_mtfield f; /* the field */
	/* objects while in front */
	int8_t star_down; /* * is down and no hold has come: its release opens the sheet */
	lv_obj_t *field, *meta_l, *meta_r, *below;
};

static struct ui_editor *ed_of(fw89_screen *s) {
	return s->editor;
}

static void redraw(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	if (!e->f.label)
		return;
	ui_mtfield_draw(&e->f, m, NULL, UI_C_TEXT, e->ext);

	char n[24];
	lv_label_set_text(e->meta_l, mt_lang_label(m->lang));
	unsigned used = m->len + e->ext_len, limit = m->max + e->ext_len;
	if (e->count)
		e->count(m->text, &used, &limit);
	snprintf(n, sizeof(n), "%u/%u", used, limit);
	lv_label_set_text(e->meta_r, n);
	ui_mtstrip_update(e->below, m);

	ui_strset(&s->pill, mt_mode_label(m));
	if (s->header)
		lv_label_set_text(lv_obj_get_child(s->header, -1), s->pill);
	bool cancel = e->opened_empty && m->len == 0;
	ui_strset(&s->sk_left, ui_tr(cancel ? "ui.cancel" : "ui.done"));
	s->sk_icon = cancel ? FW89_ICON_X : FW89_ICON_CHECK;
	ui_strset(&s->sk_right, ui_tr(m->len ? "ui.clear" : "ui.back"));
	ui_screen_refresh_chrome(s);
	ui_changed();
}

void ui_editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	lv_obj_t *col = ui_col(s->bodyobj, UI_SPACE_S);
	lv_obj_set_size(col, UI_SCREEN_W, ui_body_height(s));
	lv_obj_set_style_pad_top(col, UI_SPACE_M, 0);
	lv_obj_set_style_pad_bottom(col, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(col, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(col, LV_FLEX_ALIGN_START, 0);

	e->field = ui_box(col);
	lv_obj_set_size(e->field, LV_PCT(100), 3 * UI_TYPE_BODY_LINE + 2 * UI_SPACE_S + 2);
	ui_set_bg(e->field, UI_C_SURFACE, LV_OPA_COVER);
	lv_obj_set_style_border_width(e->field, 1, 0);
	lv_obj_set_style_border_color(e->field, ui_color(UI_C_ACCENT), 0);
	lv_obj_set_style_radius(e->field, UI_RADIUS_M, 0);
	lv_obj_set_style_pad_ver(e->field, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(e->field, UI_SPACE_M, 0);
	ui_mtfield_init(&e->f, e->field, 3);

	lv_obj_t *meta = ui_row(col, UI_SPACE_S);
	lv_obj_set_width(meta, LV_PCT(100));
	lv_obj_set_flex_align(
	        meta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	e->meta_l = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");
	e->meta_r = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");

	e->below = ui_mtstrip_create(col);
	redraw(s);
}

void ui_editor_free(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	lv_free(e->title);
	lv_free(e->ext);
	lv_free(e);
	s->editor = NULL;
}

void ui_editor_insert(fw89_screen *s, const char *sym) {
	struct ui_editor *e = ed_of(s);
	if (e && mt_insert(&e->m, sym))
		redraw(s);
}

const struct mt *ui_editor_mt(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	return e ? &e->m : NULL;
}

void ui_editor_tick(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (e && !ui_test.hold && mt_tick(&e->m, ui_ms()))
		redraw(s);
}

static void save(fw89_screen *s, bool soft) {
	struct ui_editor *e = ed_of(s);
	char text[MT_TEXT_MAX + 64];
	const char *why = NULL;
	mt_commit(&e->m);
	if (soft && e->opened_empty && e->m.len == 0) {
		fw89_screen_pop(s);
		return;
	}
	snprintf(text, sizeof(text), "%s%s", e->m.text, e->ext ? e->ext : "");
	if (!e->done || e->done(s, text, &why)) {
		fw89_screen_pop(s);
		return;
	}
	redraw(s);
	if (why)
		ui_toast_show(why, FW89_ICON_WARNING);
}

bool ui_editor_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	int d = fw89_key_digit(k);
	bool press = k->type == FW89_KEY_PRESS, nav = press || k->type == FW89_KEY_REPEAT;

	if (d >= 0) {
		if (press)
			mt_digit(m, d, ui_ms(), UI_MOTION_MULTITAP_COMMIT_MS);
		else if (k->type == FW89_KEY_LONG && m->pend == d && m->mode != MT_DIGITS) {
			char dig[2] = {(char)('0' + d), 0};
			mt_erase(m);
			mt_insert(m, dig);
		} else
			return true;
		redraw(s);
		return true;
	}
	if (k->code == FW89_KC_HASH) {
		if (press)
			mt_next_mode(m);
		else if (k->type == FW89_KEY_LONG)
			mt_toggle_digits(m);
		else
			return true;
		redraw(s);
		return true;
	}
	if (k->code == FW89_KC_STAR) {
		/* A press may become a hold (the other alphabet), so the sheet opens on the
		 * release; the pending letter is committed at once, as the sheet would. */
		if (press) {
			mt_commit(m);
			e->star_down = 1;
			redraw(s);
		} else if (k->type == FW89_KEY_LONG) {
			e->star_down = 0;
			mt_next_lang(m);
			redraw(s);
		} else if (k->type == FW89_KEY_RELEASE && e->star_down) {
			e->star_down = 0;
			ui_symbols_open(s);
		}
		return true;
	}
	switch (k->role) {
		case FW89_ROLE_SOFT_RIGHT:
			if (m->len == 0)
				return !press; /* back: the convention pops the screen */
			if (nav)
				mt_erase(m);
			break;
		case FW89_ROLE_LEFT:
			if (nav)
				mt_left(m);
			break;
		case FW89_ROLE_RIGHT:
			if (nav)
				mt_right(m);
			break;
		case FW89_ROLE_UP:
			if (press)
				mt_home(m);
			break;
		case FW89_ROLE_DOWN:
			if (press)
				mt_end(m);
			break;
		case FW89_ROLE_SOFT_LEFT:
		case FW89_ROLE_CENTER:
			if (press)
				save(s, k->role == FW89_ROLE_SOFT_LEFT);
			return true;
		default:
			return false;
	}
	redraw(s);
	return true;
}

static void editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	fw89_title(s, e->title);
	fw89_title_pill(s, mt_mode_label(&e->m));
	bool cancel = e->opened_empty && e->m.len == 0;
	fw89_softkeys(s, ui_tr(cancel ? "ui.cancel" : "ui.done"), cancel ? FW89_ICON_X : FW89_ICON_CHECK,
	        ui_tr(e->m.len ? "ui.clear" : "ui.back"));
	s->body = UI_BODY_EDITOR;
}

static const struct fw89_screen_def editor_def = {.id = "editor", .build = editor_build};

fw89_screen *fw89_editor_push(fw89_app *app, const struct fw89_editor_def *def, void *ctx) {
	struct ui_editor *e = lv_malloc_zeroed(sizeof(*e));
	LV_ASSERT_MALLOC(e);
	unsigned ext_len = def->ext ? (unsigned)tx_utf8_length(def->ext) : 0;
	unsigned max = def->max > ext_len ? def->max - ext_len : 1;
	mt_init(&e->m, def->text ? def->text : "", ui_lang_get() == UI_LANG_RU ? MT_RU : MT_EN, max,
	        def->fat_name);
	if (def->digits)
		mt_toggle_digits(&e->m);
	e->count = def->count;
	e->done = def->done;
	e->title = ui_strdup(def->title);
	e->ext = ui_strdup(def->ext);
	e->ext_len = ext_len;
	e->opened_empty = !def->text || !def->text[0];
	return ui_screen_push_with(app, &editor_def, ctx, e);
}
