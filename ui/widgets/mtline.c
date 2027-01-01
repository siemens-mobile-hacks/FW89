/* SPDX-License-Identifier: MIT */
/*
 * Drawing a multi-tap input (doc/ui/README.md, "Multi-tap editor"): the field that shows a
 * struct mt (ui/textinput/multitap.c) with its pending letter and a blinking cursor, and the
 * strip under an input: the key's letters while one is being chosen, or the key hints.
 * The editor (ui/widgets/editor.c) and the terminal (ui/widgets/terminal.c) share it.
 */
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include "ui/core.h"

static void blink_cb(lv_timer_t *t) {
	lv_obj_t *c = lv_timer_get_user_data(t);
	if (lv_obj_is_hidden(c))
		lv_obj_set_hidden(c, false);
	else
		lv_obj_set_hidden(c, true);
}

static void on_delete(lv_event_t *ev) {
	struct ui_mtfield *f = lv_event_get_user_data(ev);
	if (f->blink)
		lv_timer_delete(f->blink);
	f->blink = NULL;
	f->label = f->hl = f->ul = f->cursor = NULL;
}

/* Appends c to the recolour-escaped text in buf ("#" is doubled). */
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
	uint32_t v = ui_color_argb(c) & 0xFFFFFF;
	snprintf(out, 10, "#%06lx ", (unsigned long)v);
}

static void place_box(lv_obj_t *o, lv_obj_t *label, uint32_t a, uint32_t b, int32_t x_off,
        int32_t y_off, int32_t h) {
	lv_point_t pa, pb;
	lv_label_get_letter_pos(label, a, &pa);
	lv_label_get_letter_pos(label, b, &pb);
	int32_t w = pb.y == pa.y ? pb.x - pa.x : 1;
	lv_obj_set_pos(o, pa.x + x_off, pa.y + y_off);
	lv_obj_set_size(o, w > 1 ? w : 1, h);
}

/* --- The field ----------------------------------------------------------------------------- */

void ui_mtfield_init(struct ui_mtfield *f, lv_obj_t *box, unsigned lines) {
	memset(f, 0, sizeof(*f));
	f->lines = lines ? lines : 1;
	lv_obj_t *inner = ui_box(box);
	lv_obj_set_size(inner, LV_PCT(100), LV_PCT(100));
	f->inner = inner;
	f->hl = ui_box(inner);
	ui_set_bg(f->hl, UI_C_INPUT_SELECTION_BACKGROUND, LV_OPA_COVER);
	f->ul = ui_box(inner);
	ui_set_bg(f->ul, UI_C_INPUT_CURSOR, LV_OPA_COVER);
	f->label = ui_label(inner, UI_T_BODY, UI_C_INPUT_FOREGROUND, "");
	lv_label_set_recolor(f->label, true);
	ui_label_wrap(f->label, 0);
	lv_obj_set_style_base_dir(f->label, LV_BASE_DIR_LTR, 0);
	lv_obj_set_width(f->label, f->lines == 1 ? LV_SIZE_CONTENT : LV_PCT(100));
	f->cursor = ui_box(inner);
	ui_set_bg(f->cursor, UI_C_INPUT_CURSOR, LV_OPA_COVER);
	if (!ui_test.noanim)
		f->blink = lv_timer_create(blink_cb, 500, f->cursor);
	lv_obj_add_event_cb(inner, on_delete, LV_EVENT_DELETE, f);
}

void ui_mtfield_draw(struct ui_mtfield *f, const struct mt *m, const char *prefix,
        enum ui_color prefix_color) {
	if (!f->label)
		return;
	char *raw = f->raw, cmd[12];
	size_t o = 0, cur = mt_offset(m, m->cur),
	       pstart = m->pend >= 0 ? mt_offset(m, m->cur - 1) : cur;
	uint32_t raw_ps = 0, raw_pe = 0, raw_cur;

	raw[0] = '\0';
	if (prefix && prefix[0]) {
		color_cmd(cmd, prefix_color);
		o = put_raw(raw, o, sizeof(f->raw), cmd);
		o = put(raw, o, sizeof(f->raw), prefix, strlen(prefix));
		o = put_raw(raw, o, sizeof(f->raw), "#");
	}
	o = put(raw, o, sizeof(f->raw), m->text, pstart);
	if (m->pend >= 0) {
		color_cmd(cmd, UI_C_ACCENT_SECONDARY);
		o = put_raw(raw, o, sizeof(f->raw), cmd);
		raw_ps = (uint32_t)tx_utf8_length(raw);
		o = put(raw, o, sizeof(f->raw), m->text + pstart, cur - pstart);
		raw_pe = (uint32_t)tx_utf8_length(raw);
		o = put_raw(raw, o, sizeof(f->raw), "#");
	}
	raw_cur = (uint32_t)tx_utf8_length(raw);
	o = put(raw, o, sizeof(f->raw), m->text + cur, strlen(m->text + cur));
	if (!lv_label_get_recolor(f->label)) {
		lv_label_set_text(f->label, m->text);
		raw_cur = m->cur;
	} else
		lv_label_set_text(f->label, raw);
	lv_obj_update_layout(f->label);

	int32_t line = lv_font_get_line_height(lv_obj_get_style_text_font(f->label, 0));
	lv_point_t pc;
	lv_label_get_letter_pos(f->label, raw_cur, &pc);
	/* A single line follows the cursor horizontally, including its pending letter. */
	int32_t x = 0;
	if (f->lines == 1) {
		x = LV_MIN(0, lv_obj_get_content_width(f->inner) - pc.x - 1);
		lv_obj_set_x(f->label, x);
	}
	int32_t view = (int32_t)f->lines * line;
	if (pc.y - f->scroll + line > view)
		f->scroll = pc.y + line - view;
	if (pc.y < f->scroll)
		f->scroll = pc.y;
	lv_obj_set_y(f->label, -f->scroll);
	if (m->pend >= 0) {
		lv_obj_set_hidden(f->hl, false);
		lv_obj_set_hidden(f->ul, false);
		place_box(f->hl, f->label, raw_ps, raw_pe, x, -f->scroll, line);
		place_box(f->ul, f->label, raw_ps, raw_pe, x, -f->scroll + line - 2, 1);
	} else {
		lv_obj_set_hidden(f->hl, true);
		lv_obj_set_hidden(f->ul, true);
	}
	int32_t ch = (UI_TYPE_BODY_SIZE * 105 + 50) / 100;
	if (ch >= line)
		ch = line - 1;
	lv_obj_set_pos(f->cursor, pc.x + x, pc.y - f->scroll + (line - ch) / 2 + 1);
	lv_obj_set_size(f->cursor, 1, ch);
	lv_obj_set_hidden(f->cursor, false);
	if (f->blink)
		lv_timer_reset(f->blink);
}

void ui_mtfield_tick(struct ui_mtfield *f) {
	if (!f->blink || lv_timer_get_paused(f->blink) == ui_power.dark)
		return;
	if (ui_power.dark)
		lv_timer_pause(f->blink);
	else
		lv_timer_resume(f->blink);
}

/* --- The strip ----------------------------------------------------------------------------- */

lv_obj_t *ui_mtstrip_create(lv_obj_t *parent) {
	lv_obj_t *s = ui_box(parent);
	lv_obj_set_size(s, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_layout(s, LV_LAYOUT_FLEX);
	return s;
}

/* The candidate cells' least width: with it, the stock's longest cycle (key 0: 15 characters)
   is one row or two even ones on both screens. */
#define CELL_MIN ((UI_TYPE_BODY_SIZE * 19 + 10) / 20)

void ui_mtstrip_letters(lv_obj_t *below, const struct mt *m) {
	lv_obj_clean(below);
	lv_obj_set_flex_flow(below, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(below, 1, 0);
	lv_obj_set_style_pad_column(below, 1, 0);
	const char *set = mt_letters(m, m->pend);
	unsigned n = (unsigned)tx_utf8_length(set);
	unsigned rows = n * (CELL_MIN + 3) > (unsigned)(UI_SCREEN_W - 2 * UI_PAD) ? 2 : 1;
	unsigned per = (n + rows - 1) / rows;
	lv_obj_t *row = NULL;
	unsigned i = 0;
	for (const char *p = set; *p; i++) {
		if (!row || lv_obj_get_child_count(row) >= per) {
			row = ui_row(below, 1);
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
		ui_set_bg(cell, f ? UI_C_KEYBOARD_SELECTION_BACKGROUND : UI_C_KEYBOARD_BACKGROUND,
		        LV_OPA_COVER);
		enum ui_color tc = f ? UI_C_KEYBOARD_SELECTION_FOREGROUND : UI_C_KEYBOARD_FOREGROUND;
		if (c == '\n') {
			if (!m->multiline) {
				lv_obj_delete(cell);
				continue;
			}
			c = 0xB6;
		}
		if (c == ' ') {
			lv_obj_set_width(cell, CELL_MIN);
			lv_obj_t *sp = ui_box(cell);
			int32_t w = (UI_TYPE_BODY_SIZE * 55 + 50) / 100,
			        h = (UI_TYPE_BODY_SIZE * 3 + 5) / 10;
			lv_obj_set_size(sp, w, h);
			lv_obj_align(sp, LV_ALIGN_CENTER, 0, (UI_TYPE_BODY_SIZE * 35 + 50) / 100 / 2);
			lv_obj_set_style_border_width(sp, 1, 0);
			lv_obj_set_style_border_side(
			        sp, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_BOTTOM, 0);
			lv_obj_set_style_border_color(sp, ui_color(tc), 0);
			continue;
		}
		tx_utf8_encode(m->up ? mt_upper(c) : c, ch);
		lv_obj_t *l = ui_label(cell, f ? UI_T_BODY_STRONG : UI_T_BODY, tc, ch);
		lv_obj_center(l);
	}
}

/* Two columns; an underlined key is held. */
void ui_mtstrip_hints(lv_obj_t *below, const struct mt *m, const char *mode, bool brief) {
	lv_obj_clean(below);
	const char *texts[] = {mode, ui_tr("ui.symbols"), ui_tr("edit.modes"), ui_tr("ui.options"),
	        ".,!?", ui_tr("ui.space"), "+", ui_tr("ui.pause")};
	static const char *const caps[] = {"#", "*", "#", "*", "0", "1", "0", "0"};
	/* 0 and 1 have marks and the space only among letters; a phone number has no letters, and
	 * "+" only as its first character. */
	const bool letters = m->mode != MT_DIGITS && !brief;
	/* The square screen has room for four: the held keys are told when 0 and 1 aren't. */
	const bool held = !m->phone && !(UI_SQUARE && letters);
	const bool plus = m->phone && !m->code && (!m->text[0] || !strcmp(m->text, "0"));
	const bool shown[] = {
	        !m->phone, !m->code, held, held || (m->phone && !m->code), letters, letters, plus,
	        m->tones && !plus};
	lv_obj_set_flex_flow(below, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_row(below, 1, 0);
	lv_obj_set_style_pad_column(below, UI_SPACE_M, 0);
	int32_t colw = (UI_SCREEN_W - 2 * UI_PAD - UI_SPACE_M) / 2;
	for (unsigned i = 0; i < 8; i++) {
		if (!shown[i])
			continue;
		lv_obj_t *h = ui_row(below, UI_SPACE_S);
		lv_obj_set_width(h, colw);
		ui_keycap(h, caps[i], i == 2 || i == 3 || i >= 6);
		lv_obj_t *t = ui_label(h, UI_T_CAPTION, UI_C_TEXT2, texts[i]);
		lv_obj_set_flex_grow(t, 1);
	}
}
