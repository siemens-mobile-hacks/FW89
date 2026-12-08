/* SPDX-License-Identifier: MIT */
/*
 * The multi-tap editor screen (doc/ui/README.md, "Multi-tap editor"; the mockups' .ed): the
 * field with the pending letter and the cursor, the alphabet and length line, and below them the
 * candidate strip while a letter is pending or the key hints otherwise. The text logic is in
 * ui/textinput/multitap.c.
 */
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include "ui/core.h"

struct ui_editor {
	struct mt m;
	bool (*done)(fw89_screen *s, const char *text, const char **why);
	char *title, *ext;
	unsigned ext_len;
	/* objects while in front */
	lv_obj_t *field, *inner, *label, *hl, *ul, *cursor, *meta_l, *meta_r, *below;
	int8_t star_down; /* * is down and no hold has come: its release opens the sheet */
	lv_timer_t *blink;
	int32_t scroll;
};

static struct ui_editor *ed_of(fw89_screen *s) {
	return s->editor;
}

/* Appends c to the raw (recolour-escaped) label text. */
static size_t put(char *buf, size_t o, size_t len, const char *s, size_t n) {
	for (size_t i = 0; i < n && o + 2 < len; i++) {
		if (s[i] == '#')
			buf[o++] = '#';
		buf[o++] = s[i];
	}
	buf[o] = '\0';
	return o;
}

static size_t put_raw(char *buf, size_t o, size_t len, const char *s) {
	size_t n = strlen(s);
	if (o + n + 1 > len)
		return o;
	memcpy(buf + o, s, n + 1);
	return o + n;
}

static void color_cmd(char *out, enum ui_color c) {
	uint32_t v = ui_palette[ui_theme_get()][c] & 0xFFFFFF;
	snprintf(out, 10, "#%06lx ", (unsigned long)v);
}

static void place_box(lv_obj_t *o, lv_obj_t *label, uint32_t a, uint32_t b, int32_t y_off,
        int32_t h) {
	lv_point_t pa, pb;
	lv_label_get_letter_pos(label, a, &pa);
	lv_label_get_letter_pos(label, b, &pb);
	int32_t w = pb.y == pa.y ? pb.x - pa.x : 1;
	lv_obj_set_pos(o, pa.x, pa.y + y_off);
	lv_obj_set_size(o, w > 1 ? w : 1, h);
}

static void blink_cb(lv_timer_t *t) {
	lv_obj_t *c = lv_timer_get_user_data(t);
	if (lv_obj_is_hidden(c))
		lv_obj_set_hidden(c, false);
	else
		lv_obj_set_hidden(c, true);
}

static lv_obj_t *keycap(lv_obj_t *parent, const char *text, bool hold) {
	lv_obj_t *k = ui_label(parent, UI_T_CAPTION_STRONG, UI_C_TEXT, text);
	lv_obj_set_style_min_width(k, (UI_TYPE_CAPTION_SIZE * 3 + 1) / 2, 0);
	lv_obj_set_style_pad_hor(k, (UI_TYPE_CAPTION_SIZE + 2) / 4, 0);
	lv_obj_set_style_border_width(k, 1, 0);
	lv_obj_set_style_border_color(k, ui_color(UI_C_TEXT2), 0);
	lv_obj_set_style_radius(k, UI_RADIUS_S, 0);
	lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_height(k, UI_TYPE_CAPTION_LINE + 1);
	if (hold) {
		/* An underlined key is held. */
		lv_obj_t *bar = ui_box(k);
		lv_obj_set_size(bar, LV_PCT(100), 1);
		lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
		ui_set_bg(bar, UI_C_ACCENT, LV_OPA_COVER);
	}
	return k;
}

/* The candidate cells' least width: with it, the stock's longest cycle (key 0: 15 characters)
   is one row or two even ones on both screens. */
#define CELL_MIN ((UI_TYPE_BODY_SIZE * 19 + 10) / 20)

static void build_below(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	lv_obj_clean(e->below);
	if (m->pend >= 0) {
		lv_obj_set_flex_flow(e->below, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_style_pad_row(e->below, 1, 0);
		lv_obj_set_style_pad_column(e->below, 1, 0);
		const char *set = mt_letters(m, m->pend);
		unsigned n = (unsigned)tx_utf8_length(set);
		unsigned rows = n * (CELL_MIN + 3) > (unsigned)(UI_SCREEN_W - 2 * UI_PAD) ? 2 : 1;
		unsigned per = (n + rows - 1) / rows;
		lv_obj_t *row = NULL;
		unsigned i = 0;
		for (const char *p = set; *p; i++) {
			if (!row || lv_obj_get_child_count(row) >= per) {
				row = ui_row(e->below, 1);
				lv_obj_set_width(row, LV_PCT(100));
				lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
			}
			uint32_t c = tx_utf8_next(&p);
			bool f = i == m->idx;
			char ch[5] = {0};
			lv_obj_t *cell = ui_box(row);
			lv_obj_set_size(cell, LV_SIZE_CONTENT, UI_TYPE_BODY_LINE + 2);
			lv_obj_set_style_min_width(cell, CELL_MIN, 0);
			lv_obj_set_style_pad_hor(cell, 1, 0);
			lv_obj_set_style_radius(cell, UI_RADIUS_S, 0);
			ui_set_bg(cell, f ? UI_C_ACCENT : UI_C_SURFACE, LV_OPA_COVER);
			enum ui_color tc = f ? UI_C_ON_ACCENT : UI_C_TEXT;
			if (c == ' ') {
				lv_obj_set_width(cell, CELL_MIN);
				lv_obj_t *sp = ui_box(cell);
				int32_t w = (UI_TYPE_BODY_SIZE * 55 + 50) / 100, h = (UI_TYPE_BODY_SIZE * 3 + 5) / 10;
				lv_obj_set_size(sp, w, h);
				lv_obj_align(sp, LV_ALIGN_CENTER, 0, (UI_TYPE_BODY_SIZE * 35 + 50) / 100 / 2);
				lv_obj_set_style_border_width(sp, 1, 0);
				lv_obj_set_style_border_side(sp,
				        LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_BOTTOM, 0);
				lv_obj_set_style_border_color(sp, ui_color(tc), 0);
				continue;
			}
			tx_utf8_encode(m->up ? mt_upper(c) : c, ch);
			lv_obj_t *l = ui_label(cell, f ? UI_T_BODY_STRONG : UI_T_BODY, tc, ch);
			lv_obj_center(l);
		}
		return;
	}
	/* Key hints: two columns; an underlined key is held. */
	const char *texts[] = {mt_mode_label(m), ui_tr("ui.symbols"), "123",
	        mt_lang_label(m->lang == MT_RU ? MT_EN : MT_RU), ".,!?", ui_tr("ui.space")};
	static const char *const caps[] = {"#", "*", "#", "*", "0", "1"};
	lv_obj_set_flex_flow(e->below, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(e->below, 1, 0);
	lv_obj_set_style_pad_column(e->below, UI_SPACE_M, 0);
	int32_t colw = (UI_SCREEN_W - 2 * UI_PAD - UI_SPACE_M) / 2;
	for (unsigned i = 0; i < 6; i++) {
		lv_obj_t *h = ui_row(e->below, UI_SPACE_S);
		lv_obj_set_width(h, colw);
		keycap(h, caps[i], i == 2 || i == 3);
		lv_obj_t *t = ui_label(h, UI_T_CAPTION, UI_C_TEXT2, texts[i]);
		lv_obj_set_flex_grow(t, 1);
	}
}

static void redraw(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	struct mt *m = &e->m;
	if (!e->label)
		return;
	static char raw[MT_TEXT_MAX * 2 + 64];
	char cmd[12];
	size_t o = 0, cur = mt_offset(m, m->cur), pstart = m->pend >= 0 ? mt_offset(m, m->cur - 1) : cur;
	uint32_t raw_ps = 0, raw_pe = 0, raw_cur;

	raw[0] = '\0';
	o = put(raw, o, sizeof(raw), m->text, pstart);
	if (m->pend >= 0) {
		color_cmd(cmd, UI_C_ACCENT);
		o = put_raw(raw, o, sizeof(raw), cmd);
		raw_ps = (uint32_t)tx_utf8_length(raw);
		o = put(raw, o, sizeof(raw), m->text + pstart, cur - pstart);
		raw_pe = (uint32_t)tx_utf8_length(raw);
		o = put_raw(raw, o, sizeof(raw), "#");
	}
	raw_cur = (uint32_t)tx_utf8_length(raw);
	o = put(raw, o, sizeof(raw), m->text + cur, strlen(m->text + cur));
	if (e->ext && e->ext[0]) {
		color_cmd(cmd, UI_C_TEXT3);
		o = put_raw(raw, o, sizeof(raw), cmd);
		o = put(raw, o, sizeof(raw), e->ext, strlen(e->ext));
		o = put_raw(raw, o, sizeof(raw), "#");
	}
	lv_label_set_text(e->label, raw);
	lv_obj_update_layout(e->label);

	int32_t line = UI_TYPE_BODY_LINE;
	lv_point_t pc;
	lv_label_get_letter_pos(e->label, raw_cur, &pc);
	int32_t view = 3 * line;
	if (pc.y - e->scroll + line > view)
		e->scroll = pc.y + line - view;
	if (pc.y < e->scroll)
		e->scroll = pc.y;
	lv_obj_set_y(e->label, -e->scroll);
	if (m->pend >= 0) {
		lv_obj_set_hidden(e->hl, false);
		lv_obj_set_hidden(e->ul, false);
		place_box(e->hl, e->label, raw_ps, raw_pe, -e->scroll, line);
		place_box(e->ul, e->label, raw_ps, raw_pe, -e->scroll + line - 2, 1);
	} else {
		lv_obj_set_hidden(e->hl, true);
		lv_obj_set_hidden(e->ul, true);
	}
	int32_t ch = (UI_TYPE_BODY_SIZE * 105 + 50) / 100;
	lv_obj_set_pos(e->cursor, pc.x, pc.y - e->scroll + (line - ch) / 2 + 1);
	lv_obj_set_size(e->cursor, 1, ch);
	lv_obj_set_hidden(e->cursor, false);
	if (e->blink)
		lv_timer_reset(e->blink);

	char n[24];
	lv_label_set_text(e->meta_l, mt_lang_label(m->lang));
	snprintf(n, sizeof(n), "%u/%u", m->len + e->ext_len, m->max + e->ext_len);
	lv_label_set_text(e->meta_r, n);
	build_below(s);

	ui_strset(&s->pill, mt_mode_label(m));
	if (s->header)
		lv_label_set_text(lv_obj_get_child(s->header, -1), s->pill);
	ui_strset(&s->sk_right, ui_tr(m->len ? "ui.clear" : "ui.back"));
	ui_screen_refresh_chrome(s);
	ui_changed();
}

static void on_delete(lv_event_t *ev) {
	struct ui_editor *e = lv_event_get_user_data(ev);
	if (e->blink)
		lv_timer_delete(e->blink);
	e->blink = NULL;
	e->label = NULL;
}

void ui_editor_build(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	lv_obj_t *col = ui_col(s->bodyobj, UI_SPACE_S);
	lv_obj_set_size(col, UI_SCREEN_W, ui_body_height(s));
	lv_obj_set_style_pad_top(col, UI_SPACE_M, 0);
	lv_obj_set_style_pad_bottom(col, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(col, UI_PAD, 0);
	lv_obj_set_style_flex_cross_place(col, LV_FLEX_ALIGN_START, 0);
	lv_obj_add_event_cb(col, on_delete, LV_EVENT_DELETE, e);

	e->field = ui_box(col);
	lv_obj_set_size(e->field, LV_PCT(100), 3 * UI_TYPE_BODY_LINE + 2 * UI_SPACE_S + 2);
	ui_set_bg(e->field, UI_C_SURFACE, LV_OPA_COVER);
	lv_obj_set_style_border_width(e->field, 1, 0);
	lv_obj_set_style_border_color(e->field, ui_color(UI_C_ACCENT), 0);
	lv_obj_set_style_radius(e->field, UI_RADIUS_M, 0);
	lv_obj_set_style_pad_ver(e->field, UI_SPACE_S, 0);
	lv_obj_set_style_pad_hor(e->field, UI_SPACE_M, 0);
	e->inner = ui_box(e->field);
	lv_obj_set_size(e->inner, LV_PCT(100), LV_PCT(100));
	e->hl = ui_box(e->inner);
	ui_set_bg(e->hl, UI_C_ACCENT_SOFT, LV_OPA_COVER);
	e->ul = ui_box(e->inner);
	ui_set_bg(e->ul, UI_C_ACCENT, LV_OPA_COVER);
	e->label = ui_label(e->inner, UI_T_BODY, UI_C_TEXT, "");
	lv_label_set_recolor(e->label, true);
	ui_label_wrap(e->label, 0);
	lv_obj_set_style_base_dir(e->label, LV_BASE_DIR_LTR, 0);
	lv_obj_set_width(e->label, LV_PCT(100));
	e->cursor = ui_box(e->inner);
	ui_set_bg(e->cursor, UI_C_ACCENT, LV_OPA_COVER);
	if (!ui_test.noanim)
		e->blink = lv_timer_create(blink_cb, 500, e->cursor);

	lv_obj_t *meta = ui_row(col, UI_SPACE_S);
	lv_obj_set_width(meta, LV_PCT(100));
	lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	e->meta_l = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");
	e->meta_r = ui_label(meta, UI_T_CAPTION, UI_C_TEXT3, "");

	e->below = ui_box(col);
	lv_obj_set_size(e->below, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_layout(e->below, LV_LAYOUT_FLEX);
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

/* The symbol sheet is open (the press opened it) and * is held: the other alphabet. */
void ui_editor_hold_star(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (!e)
		return;
	ui_screen_overlay_close(s);
	mt_next_lang(&e->m);
	redraw(s);
}

void ui_editor_tick(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	if (e && !ui_test.hold && mt_tick(&e->m, ui_ms()))
		redraw(s);
}

static void save(fw89_screen *s) {
	struct ui_editor *e = ed_of(s);
	char text[MT_TEXT_MAX + 64];
	const char *why = NULL;
	mt_commit(&e->m);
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
		/* A press may become a hold (the other alphabet), so the sheet waits for the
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
				save(s);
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
	fw89_softkeys(s, ui_tr("ui.done"), FW89_ICON_CHECK, ui_tr(e->m.len ? "ui.clear" : "ui.back"));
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
	e->done = def->done;
	e->title = ui_strdup(def->title);
	e->ext = ui_strdup(def->ext);
	e->ext_len = ext_len;
	return ui_screen_push_with(app, &editor_def, ctx, e);
}
