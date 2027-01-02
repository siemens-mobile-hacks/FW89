/* SPDX-License-Identifier: MIT */
/*
 * A screen's overlays (doc/ui/README.md, "Overlays"; the mockups' .ov, .pop, .dlg, .symg): the
 * options sheet, dialogs, the progress dialog and the editor's symbol table. They cover the
 * screen above the softkey bar, over a scrim, and take the softkeys while open.
 */
#include <fw89/system/ui.h>
#include <stdio.h>
#include <string.h>

#include "emoji_page.h"
#include "ui/core.h"
#ifdef FW89_CJK_PACKAGE
#include "ui/emoji_font.h"
#endif

#include "sdk_port.h"

#define EMOJI_COLS 7
#define SYM_MAX    64
/* Above and below the tallest dialog. */
#define DIALOG_MARGIN (UI_SQUARE ? UI_SPACE_XS : UI_SPACE_S)

lv_obj_t *ui_overlay_area(lv_obj_t *parent, bool scrim, lv_flex_align_t place) {
	lv_obj_t *a = ui_box(parent);
	lv_obj_set_size(a, UI_SCREEN_W, UI_SCREEN_H - UI_BAR_SOFTKEY);
	lv_obj_set_pos(a, 0, 0);
	if (scrim)
		ui_set_bg(a, UI_C_DIALOG_SCRIM, ui_color_opa(UI_C_DIALOG_SCRIM));
	lv_obj_set_flex_flow(a, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(a, place, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	return a;
}

static lv_obj_t *card(lv_obj_t *area, int32_t width) {
	lv_obj_t *c = ui_col(area, UI_SPACE_S);
	lv_obj_set_width(c, width);
	ui_set_bg(c, UI_C_DIALOG_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_border_color(c, ui_color(UI_C_DIALOG_BORDER), 0);
	lv_obj_set_style_border_width(c, 1, 0);
	lv_obj_set_style_radius(c, UI_RADIUS_L, 0);
	lv_obj_set_style_flex_cross_place(c, LV_FLEX_ALIGN_START, 0);
	return c;
}

static enum ui_color tone_color(uint8_t tone) {
	return tone == FW89_DIALOG_DANGER ? UI_C_SEMANTIC_ERROR
	       : tone == FW89_DIALOG_WARNING ? UI_C_SEMANTIC_WARNING
	                                : UI_C_SEMANTIC_INFO;
}

/* A text of at most `lines` lines, ending in an ellipsis. */
static lv_obj_t *clamped(
        lv_obj_t *parent, enum ui_type t, enum ui_color c, const char *text, int lines) {
	lv_obj_t *l = ui_label(parent, t, c, text);
	lv_obj_set_width(l, LV_PCT(100));
	ui_label_wrap(l, lines);
	return l;
}

static lv_obj_t *wrapped(lv_obj_t *parent, enum ui_type t, enum ui_color c, const char *text) {
	lv_obj_t *l = ui_label(parent, t, c, text);
	lv_obj_set_width(l, LV_PCT(100));
	ui_label_wrap(l, 0);
	return l;
}

lv_obj_t *ui_dialog_card(lv_obj_t *area, uint16_t icon, enum ui_color tone, const char *title) {
	lv_obj_t *c = card(area, UI_SCREEN_W - 2 * UI_PAD);
	lv_obj_set_style_pad_all(c, UI_SPACE_M, 0);
	if (UI_SQUARE) {
		lv_obj_set_style_pad_ver(c, UI_SPACE_S, 0);
		lv_obj_set_style_pad_row(c, UI_SPACE_XS, 0);
	}
	lv_obj_t *dh = ui_row(c, UI_SPACE_M);
	lv_obj_set_width(dh, LV_PCT(100));
	ui_icon(dh, icon | FW89_ICON_FILL, UI_IS_LIST, tone);
	lv_obj_t *t = ui_label(dh, UI_T_BODY_STRONG, UI_C_DIALOG_TITLE, title);
	lv_obj_set_flex_grow(t, 1);
	lv_obj_set_width(t, 1);
	ui_label_wrap(t, 2);
	return c;
}

/* A meta line: caption text2, items spread out. */
static lv_obj_t *meta(lv_obj_t *parent, const char *a, const char *b) {
	lv_obj_t *m = ui_row(parent, UI_SPACE_S);
	lv_obj_set_width(m, LV_PCT(100));
	lv_obj_set_flex_align(
	        m, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	ui_label(m, UI_T_CAPTION, UI_C_DIALOG_SECONDARY_FOREGROUND, a);
	if (b)
		ui_label(m, UI_T_CAPTION, UI_C_DIALOG_SECONDARY_FOREGROUND, b);
	return m;
}

static int32_t fill_pct(unsigned percent) {
	return LV_PCT(percent > 100 ? 100 : (int32_t)percent);
}

static void dialog_scroll(struct ui_dialog_state *st, int32_t to) {
	int32_t room = lv_obj_get_style_height(lv_obj_get_parent(st->thumb), 0) -
	               lv_obj_get_style_height(st->thumb, 0);
	st->scroll = to < 0 ? 0 : to > st->scroll_max ? st->scroll_max : to;
	lv_obj_set_y(st->text_l, -st->scroll);
	lv_obj_set_y(st->thumb, room * st->scroll / st->scroll_max);
	ui_changed();
}

/* Cuts the text's box down to what the screen has room for, with a scrollbar. */
static void dialog_fit(struct ui_dialog_state *st, lv_obj_t *area, lv_obj_t *c, lv_obj_t *text) {
	lv_obj_update_layout(area);
	int32_t over = lv_obj_get_height(c) - (UI_SCREEN_H - UI_BAR_SOFTKEY - 2 * DIALOG_MARGIN);
	if (over <= 0)
		return;
	lv_obj_t *box = ui_box(c);
	lv_obj_set_width(box, LV_PCT(100));
	lv_obj_set_parent(text, box);
	lv_obj_set_style_pad_right(text, UI_SPACE_S, 0);
	lv_obj_update_layout(area);
	/* The bar's room can break the text into more lines. */
	int32_t full = lv_obj_get_height(text);
	lv_obj_set_height(box, 0);
	lv_obj_update_layout(area);
	int32_t h = UI_SCREEN_H - UI_BAR_SOFTKEY - 2 * DIALOG_MARGIN - lv_obj_get_height(c);
	if (h < UI_TYPE_BODY_LINE)
		h = UI_TYPE_BODY_LINE;
	h -= h % UI_TYPE_BODY_LINE;
	lv_obj_set_height(box, h);
	st->scroll_max = full - h;
	if (st->scroll_max <= 0) {
		st->scroll_max = 0;
		return;
	}
	st->text_l = text;
	lv_obj_t *track = ui_box(box);
	lv_obj_set_size(track, 2, h);
	lv_obj_align(track, LV_ALIGN_TOP_RIGHT, 0, 0);
	ui_set_bg(track, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
	st->thumb = ui_box(track);
	lv_obj_set_size(st->thumb, 2, h * h / full > 4 ? h * h / full : 4);
	ui_set_bg(st->thumb, UI_C_SCROLLBAR_ACTIVE_THUMB, LV_OPA_COVER);
	dialog_scroll(st, st->scroll);
}

static void build_dialog(fw89_screen *s, lv_obj_t *area) {
	const struct fw89_dialog *d = &s->dialog.d;
	s->dialog.scroll_max = 0;
	lv_obj_t *c = ui_dialog_card(area, d->icon, tone_color(d->tone), d->title);
	if (d->subject)
		clamped(c, UI_T_BODY, UI_C_DIALOG_FOREGROUND, d->subject, 2);
	if (d->subject_info) {
		lv_obj_t *l = lv_obj_get_child(meta(c, d->subject_info, NULL), 0);
		lv_obj_set_flex_grow(l, 1);
		ui_label_data(l, false);
	}
	if (d->text)
		dialog_fit(&s->dialog, area, c,
		        wrapped(c, UI_T_BODY, UI_C_DIALOG_SECONDARY_FOREGROUND, d->text));
}

static void build_progress(fw89_screen *s, lv_obj_t *area) {
	struct ui_progress_state *p = &s->progress;
	char pct[16];
	lv_obj_t *c = ui_dialog_card(area, p->icon, UI_C_SEMANTIC_INFO, p->title);
	p->item_l = clamped(c, UI_T_BODY, UI_C_DIALOG_FOREGROUND, p->item ? p->item : "…", 1);
	lv_obj_t *pb = ui_box(c);
	lv_obj_set_size(pb, LV_PCT(100), UI_PROGRESS);
	lv_obj_set_style_radius(pb, 2, 0);
	ui_set_bg(pb, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	p->fill = ui_box(pb);
	lv_obj_set_size(p->fill, fill_pct(p->percent), UI_PROGRESS);
	lv_obj_set_style_radius(p->fill, 2, 0);
	ui_set_bg(p->fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
	snprintf(pct, sizeof(pct), "%u %%", p->percent);
	lv_obj_t *m = meta(c, p->counts ? p->counts : "", pct);
	lv_obj_set_flex_align(m, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	p->counts_l = lv_obj_get_child(m, 0);
	lv_obj_set_flex_grow(p->counts_l, 1);
	ui_label_wrap(p->counts_l, 2);
	p->pct_l = lv_obj_get_child(m, 1);
	p->bytes_l = p->bytes ? lv_obj_get_child(meta(c, p->bytes, NULL), 0) : NULL;
}

/* The sheet's frame: raised, rounded at the top (the bottom corners hang below the area). */
static lv_obj_t *sheet_frame(lv_obj_t *area, const char *title) {
	lv_obj_t *pop = ui_col(area, 0);
	lv_obj_set_width(pop, UI_SCREEN_W);
	ui_set_bg(pop, UI_C_DIALOG_BACKGROUND, LV_OPA_COVER);
	lv_obj_set_style_radius(pop, UI_RADIUS_L, 0);
	lv_obj_set_style_border_side(pop, LV_BORDER_SIDE_TOP, 0);
	lv_obj_set_style_border_width(pop, 1, 0);
	lv_obj_set_style_border_color(pop, ui_color(UI_C_DIALOG_BORDER), 0);
	lv_obj_set_style_pad_top(pop, UI_SPACE_XS, 0);
	lv_obj_set_style_pad_bottom(pop, UI_RADIUS_L, 0);
	lv_obj_set_style_margin_bottom(pop, -UI_RADIUS_L, 0);
	lv_obj_set_style_flex_cross_place(pop, LV_FLEX_ALIGN_START, 0);
	lv_obj_t *t = ui_label(pop, UI_T_CAPTION_STRONG, UI_C_DIALOG_SECONDARY_FOREGROUND, title);
	lv_obj_set_width(t, LV_PCT(100));
	lv_obj_set_style_pad_hor(t, UI_PAD, 0);
	lv_obj_set_style_pad_ver(t, UI_SPACE_XS, 0);
	lv_obj_set_height(t, UI_TYPE_CAPTION_LINE + 2 * UI_SPACE_XS);
	lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
	return pop;
}

/* The rows the sheet shows: n of them from *first, the focus near the middle. */
static unsigned sheet_window(const struct ui_sheet *sh, unsigned *first) {
	int32_t maxh = UI_SCREEN_H - (UI_SQUARE ? 0 : UI_BAR_STATUS) - UI_BAR_SOFTKEY -
	               UI_TYPE_CAPTION_LINE - 2 * UI_SPACE_XS - 4;
	unsigned n = sh->count, fit = (unsigned)(maxh / UI_ROW_SINGLE);
	if (n > fit)
		n = fit;
	int s0 = (int)sh->focus - (int)n / 2;
	if (s0 > (int)(sh->count - n))
		s0 = (int)(sh->count - n);
	if (s0 < 0)
		s0 = 0;
	*first = (unsigned)s0;
	return n;
}

static bool key_legend(const char *keys) {
	while (*keys) {
		keys++;
		if (*keys == '~')
			keys++;
		size_t len = strcspn(keys, "\t");
		if (!(len == 1 && strchr("0123456789*#<>", *keys)) &&
		        !(len == 2 && !strncmp(keys, "OK", 2)) && !(len == 4 && !strncmp(keys, "Send", 4)))
			return false;
		keys += len;
	}
	return true;
}

/* The item with KEY among its legends, or -1. */
static int legend_item(const struct ui_sheet *sh, char key) {
	for (unsigned i = 0; i < sh->count; i++) {
		const char *at = sh->items[i] ? strchr(sh->items[i], '\t') : NULL;
		if (!at || !key_legend(at))
			continue;
		for (; at; at = strchr(at + 1, '\t'))
			if (at[1] == key && (!at[2] || at[2] == '\t'))
				return (int)i;
	}
	return -1;
}

static lv_obj_t *sheet_row(lv_obj_t *rows, const struct ui_sheet *sh, unsigned i) {
	unsigned idx = sh->first + i;
	struct fw89_row r = {
	        .kind = FW89_ROW_SINGLE, .icon = sh->marks[idx].icon, .usage_per_mille = -1, .label = sh->items[idx]};
	/* Only short, explicit key legends are split off. The item itself stays
	 * intact when the sheet scrolls and reconstructs its rows. */
	const char *legend = r.label ? strchr(r.label, '\t') : NULL;
	char name[160];
	if (legend && legend - r.label < (int)sizeof(name) && key_legend(legend)) {
		size_t n = legend - r.label;
		memcpy(name, r.label, n);
		name[n] = 0;
		r.label = name;
		r.number = legend;
		r.label_scrolls = true;
	}
	const struct ui_sheet_mark *mark = &sh->marks[idx];
	if (mark->switches) {
		r.tail = UI_TAIL_SWITCH;
		r.on = mark->on;
	}
	return ui_row_create_at(rows, &r, idx == sh->focus, true, 0, (int32_t)i * UI_ROW_SINGLE);
}

/* The rows and the scroll bar, in the rows' box. */
static void sheet_rows(struct ui_sheet *sh, lv_obj_t *rows) {
	unsigned n = sheet_window(sh, &sh->first);
	int s0 = (int)sh->first;
	lv_obj_set_size(rows, UI_SCREEN_W, (int32_t)n * UI_ROW_SINGLE);
	for (unsigned i = 0; i < n; i++)
		sheet_row(rows, sh, i);
	if (sh->count > n) {
		int32_t h = (int32_t)n * UI_ROW_SINGLE, c = (int32_t)sh->count, nn = (int32_t)n;
		lv_obj_t *bar = ui_box(rows);
		lv_obj_set_size(bar, UI_SCROLLBAR, h);
		lv_obj_align(bar, LV_ALIGN_TOP_RIGHT, -1, 0);
		lv_obj_set_style_radius(bar, 2, 0);
		ui_set_bg(bar, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
		lv_obj_t *th = ui_box(bar);
		lv_obj_set_size(th, UI_SCROLLBAR, (nn * nn * UI_ROW_SINGLE + c / 2) / c);
		/* s0 / (c - n) * (n - n * n / c) * row */
		lv_obj_set_y(th, (int32_t)(((int64_t)s0 * (nn * c - nn * nn) * UI_ROW_SINGLE +
		                                   (int64_t)(c - nn) * c / 2) /
		                           ((int64_t)(c - nn) * c)));
		lv_obj_set_style_radius(th, 2, 0);
		ui_set_bg(th, UI_C_SCROLLBAR_THUMB, LV_OPA_COVER);
	}
}

static void build_sheet(fw89_screen *s, lv_obj_t *area) {
	struct ui_sheet *sh = &s->sheet;
	lv_obj_t *pop = sheet_frame(area, sh->title);
	sh->rows = ui_box(pop);
	sheet_rows(sh, sh->rows);
}

/* A move of the focus from `from`: within the same window only the two rows change (each made
   again in its place, under the scroll bar); a window that scrolls remakes the rows' box. */
static void sheet_moved(fw89_screen *s, unsigned from) {
	struct ui_sheet *sh = &s->sheet;
	unsigned first, n = sheet_window(sh, &first);
	if (!sh->rows || first != sh->first) {
		if (!sh->rows) {
			ui_overlay_build(s);
			return;
		}
		lv_obj_clean(sh->rows);
		sheet_rows(sh, sh->rows);
		ui_changed();
		return;
	}
	unsigned idx[2] = {from - first, sh->focus - first};
	for (unsigned k = 0; k < 2; k++) {
		if (idx[k] >= n || (k == 1 && idx[1] == idx[0]))
			continue;
		lv_obj_t *old = lv_obj_get_child(sh->rows, (int32_t)idx[k]);
		if (ui_row_refocus(old, idx[k] + first == sh->focus))
			continue;
		lv_obj_t *o = sheet_row(sh->rows, sh, idx[k]);
		ui_obj_move_to_index_quiet(o, (int32_t)idx[k]);
		lv_obj_delete(old);
	}
	ui_changed();
}

_Static_assert(sizeof(emoji) / sizeof(emoji[0]) <= SYM_MAX, "SYM_MAX");

static bool emoji_offered(fw89_screen *s) {
#ifdef FW89_CJK_PACKAGE
	return ui_editor_prose(s) && ui_emoji_ready();
#else
	(void)s;
	return false;
#endif
}

struct symbols {
	const char *const *sym; /* "": a hole that fills up a row */
	unsigned count, cols;
};

static struct symbols symbol_page(const fw89_screen *s) {
	if (s->sym_emoji)
		return (struct symbols){emoji, sizeof(emoji) / sizeof(emoji[0]), EMOJI_COLS};
	const struct mt_symbol_table *t = UI_SCREEN_W >= 240 ? &mt_symbols_240 : &mt_symbols_132;
	return (struct symbols){t->sym, t->count, t->cols};
}

/* What the symbol goes into. */
static const struct mt *input_mt(fw89_screen *s) {
	return s->term ? ui_term_mt(s) : ui_editor_mt(s);
}

static void build_symbols(fw89_screen *s, lv_obj_t *area) {
	char title[64];
	const struct mt *m = input_mt(s);
	struct symbols p = symbol_page(s);
	if (s->sym_emoji)
		snprintf(title, sizeof(title), "%s", ui_tr("ui.emoji"));
	else if (emoji_offered(s))
		snprintf(title, sizeof(title), "%s (# %s)", ui_tr("ui.symbols"), ui_tr("ui.emoji"));
	else
		snprintf(title, sizeof(title), "%s", ui_tr("ui.symbols"));
	lv_obj_t *pop = sheet_frame(area, title);
	lv_obj_t *grid = ui_box(pop);
	int32_t cw = (UI_SCREEN_W - 2 * UI_PAD - ((int32_t)p.cols - 1)) / (int32_t)p.cols,
	        ch = UI_ROW_SINGLE - 2;
	unsigned rows = (p.count + p.cols - 1) / p.cols;
	/* The rows that fit; the page follows the cursor. */
	int32_t room = UI_SQUARE ? UI_SCREEN_H - UI_BAR_SOFTKEY - UI_TYPE_CAPTION_LINE - 4 * UI_SPACE_S
	                         : UI_SCREEN_H * 3 / 5;
	unsigned fit = (unsigned)(room / (ch + 1)), at = s->sym_focus / p.cols, top = 0;
	if (rows > fit) {
		top = at >= fit ? at - fit + 1 : 0;
		rows = fit;
	}
	lv_obj_set_size(grid, UI_SCREEN_W, (int32_t)rows * (ch + 1) - 1 + UI_SPACE_S);
	for (unsigned i = top * p.cols; i < p.count && i < (top + rows) * p.cols; i++) {
		if (!*p.sym[i])
			continue;
		bool f = i == s->sym_focus, allowed = !m || mt_symbol_allowed(m, p.sym[i]);
		lv_obj_t *cell = ui_label(grid, UI_T_BODY,
		        f         ? UI_C_KEYBOARD_SELECTION_FOREGROUND
		        : allowed ? UI_C_KEYBOARD_FOREGROUND
		                  : UI_C_TEXT3,
		        *p.sym[i] == '\n' ? "¶" : p.sym[i]);
		lv_obj_set_size(cell, cw, ch);
		lv_obj_set_pos(cell, UI_PAD + (int32_t)(i % p.cols) * (cw + 1),
		        (int32_t)(i / p.cols - top) * (ch + 1));
		lv_obj_set_style_text_align(cell, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_pad_top(cell, (ch - UI_TYPE_BODY_LINE) / 2, 0);
		if (f) {
			ui_set_bg(cell, UI_C_KEYBOARD_SELECTION_BACKGROUND, LV_OPA_COVER);
			lv_obj_set_style_radius(cell, UI_RADIUS_S, 0);
		}
	}
}

void ui_overlay_build(fw89_screen *s) {
	if (s->ovobj)
		lv_obj_delete(s->ovobj);
	s->ovobj = NULL;
	s->sheet.rows = NULL;
	s->progress.item_l = NULL;
	if (!s->obj || s->ov == UI_OV_NONE)
		return;
	bool mid = s->ov == UI_OV_DIALOG || s->ov == UI_OV_PROGRESS;
	lv_obj_t *a = ui_overlay_area(s->obj, true, mid ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_END);
	s->ovobj = a;
	switch (s->ov) {
		case UI_OV_SHEET:
			build_sheet(s, a);
			break;
		case UI_OV_DIALOG:
			build_dialog(s, a);
			break;
		case UI_OV_PROGRESS:
			build_progress(s, a);
			break;
		case UI_OV_SYMBOLS:
			build_symbols(s, a);
			break;
		default:
			break;
	}
	lv_obj_move_foreground(s->softkeys);
	ui_changed();
}

void ui_overlay_softkeys(const fw89_screen *s, const char **l, uint16_t *icon, const char **r) {
	switch (s->ov) {
		case UI_OV_SHEET:
			*l = ui_tr("ui.select");
			*icon = FW89_ICON_CHECK;
			*r = ui_tr("ui.back");
			break;
		case UI_OV_SYMBOLS:
			*l = ui_tr("ui.insert");
			*icon = FW89_ICON_CHECK;
			*r = ui_tr("ui.back");
			break;
		case UI_OV_DIALOG:
			*l = s->dialog.d.accept_label;
			*icon = FW89_ICON_NONE;
			*r = s->dialog.d.dismiss_label;
			break;
		case UI_OV_PROGRESS:
			*l = NULL;
			*icon = FW89_ICON_NONE;
			/* A store job goes on without its dialog, like what can't be cancelled. */
			*r = ui_tr(!s->progress.cancelled || s->progress.cancelled == sdk_store_progress_hidden
			                   ? "ui.hide"
			                   : "ui.cancel");
			break;
		default:
			break;
	}
}

static bool is_press(const struct fw89_key *k) {
	return k->type == FW89_KEY_PRESS;
}

static bool nav(const struct fw89_key *k) {
	return k->type == FW89_KEY_PRESS || k->type == FW89_KEY_REPEAT;
}

static void sheet_choose(fw89_screen *s, int index) {
	void (*chosen)(fw89_screen *, int) = s->sheet.chosen;
	void (*closed)(fw89_screen *) = s->sheet.closed;
	bool canceled = index < 0 && s->sheet.by_id;
	int id = s->sheet.by_id && !canceled ? s->sheet.ids[index] : index;
	ui_screen_overlay_close(s);
	if (canceled) {
		if (closed)
			closed(s);
	} else if (chosen)
		chosen(s, id);
}

static bool sheet_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_sheet *sh = &s->sheet;
	int d = fw89_key_digit(k);
	if (nav(k) && (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		unsigned from = sh->focus;
		sh->focus = (sh->focus + sh->count + (k->role == FW89_KEY_ROLE_UP ? -1u : 1u)) % sh->count;
		sheet_moved(s, from);
		return true;
	}
	if (!is_press(k))
		return true;
	if (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT)
		sheet_choose(s, (int)sh->focus);
	else if (d >= 1 && (unsigned)d <= sh->count)
		sheet_choose(s, d - 1);
	else if (k->code == FW89_KEY_CODE_STAR || k->code == FW89_KEY_CODE_HASH) {
		int item = legend_item(sh, k->code == FW89_KEY_CODE_STAR ? '*' : '#');
		if (item >= 0)
			sheet_choose(s, item);
	} else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)
		sheet_choose(s, -1);
	return true;
}

static void dialog_done(fw89_screen *s, bool left) {
	void (*done)(fw89_screen *, bool) = s->dialog.d.answered;
	ui_screen_overlay_close(s);
	if (done)
		done(s, left);
}

static bool dialog_key(fw89_screen *s, const struct fw89_key *k) {
	struct ui_dialog_state *st = &s->dialog;
	if (st->scroll_max && nav(k) && (k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		dialog_scroll(st, st->scroll + (k->role == FW89_KEY_ROLE_UP ? -2 : 2) * UI_TYPE_BODY_LINE);
		return true;
	}
	if (!is_press(k))
		return true;
	const struct fw89_dialog *d = &s->dialog.d;
	if (k->role == FW89_KEY_ROLE_CENTER && !d->accept_label != !d->dismiss_label)
		dialog_done(s, d->accept_label != NULL);
	else if (k->role == FW89_KEY_ROLE_SOFT_LEFT && d->accept_label)
		dialog_done(s, true);
	else if ((k->role == FW89_KEY_ROLE_SOFT_RIGHT && d->dismiss_label) || k->role == FW89_KEY_ROLE_END)
		dialog_done(s, false);
	return true;
}

static bool progress_key(fw89_screen *s, const struct fw89_key *k) {
	if (is_press(k) && (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END)) {
		void (*cancelled)(fw89_screen *) = s->progress.cancelled;
		ui_screen_overlay_close(s);
		if (cancelled)
			cancelled(s);
		return true;
	}
	/* The screen's own key function still sees the keys: Pictures goes on to the next picture
	   while one opens. Under a store job's progress there is nothing to do but hide it. */
	if (s->def->key && s->progress.cancelled != sdk_store_progress_hidden)
		s->def->key(s, k);
	return true;
}

static unsigned symbol_step(const struct symbols *p, unsigned f, enum fw89_key_role role) {
	unsigned rows = (p->count + p->cols - 1) / p->cols, row = f / p->cols, col = f % p->cols;
	if (role == FW89_KEY_ROLE_LEFT || role == FW89_KEY_ROLE_RIGHT) {
		do
			f = (f + (role == FW89_KEY_ROLE_LEFT ? p->count - 1 : 1)) % p->count;
		while (!*p->sym[f]);
		return f;
	}
	row = (row + (role == FW89_KEY_ROLE_UP ? rows - 1 : 1)) % rows;
	f = LV_MIN(row * p->cols + col, p->count - 1);
	while (!*p->sym[f]) /* a short row: its last symbol, as in the stock */
		f--;
	return f;
}

static bool symbols_key(fw89_screen *s, const struct fw89_key *k) {
	struct symbols p = symbol_page(s);
	if (nav(k) && (k->role == FW89_KEY_ROLE_LEFT || k->role == FW89_KEY_ROLE_RIGHT ||
	                      k->role == FW89_KEY_ROLE_UP || k->role == FW89_KEY_ROLE_DOWN)) {
		s->sym_focus = symbol_step(&p, s->sym_focus, k->role);
		ui_overlay_build(s);
		return true;
	}
	if (!is_press(k))
		return true;
	if (k->role == FW89_KEY_ROLE_CENTER || k->role == FW89_KEY_ROLE_SOFT_LEFT) {
		const struct mt *m = input_mt(s);
		const char *sym = p.sym[s->sym_focus];
		if (m && !mt_symbol_allowed(m, sym))
			return true;
		ui_screen_overlay_close(s);
		if (s->term)
			ui_term_insert(s, sym);
		else
			ui_editor_insert(s, sym);
	} else if (k->code == FW89_KEY_CODE_HASH && !s->sym_emoji && emoji_offered(s)) {
		s->sym_emoji = true;
		s->sym_focus = 0;
		ui_overlay_build(s);
	} else if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_END ||
	           k->code == FW89_KEY_CODE_STAR) {
		ui_screen_overlay_close(s);
	}
	return true;
}

bool ui_overlay_key(fw89_screen *s, const struct fw89_key *k) {
	switch (s->ov) {
		case UI_OV_SHEET:
			return sheet_key(s, k);
		case UI_OV_DIALOG:
			return dialog_key(s, k);
		case UI_OV_PROGRESS:
			return progress_key(s, k);
		case UI_OV_SYMBOLS:
			return symbols_key(s, k);
		default:
			return false;
	}
}

static void open_overlay(fw89_screen *s, enum ui_overlay ov) {
	s->ov = ov;
	s->ov_stays = false;
	if (!s->obj)
		return;
	ui_overlay_build(s);
	ui_screen_refresh_softkeys(s);
}

/* --- fw89/ui.h ------------------------------------------------------------------------------ */

void ui_sheet_marked(fw89_screen *s, const char *title, const char *const *items,
        const struct ui_sheet_mark *marks, unsigned count, unsigned focus,
        void (*chosen)(fw89_screen *s, int index)) {
	if (s->ov != UI_OV_NONE)
		ui_screen_overlay_close(s);
	if (count > UI_SHEET_MAX)
		count = UI_SHEET_MAX;
	ui_strset(&s->sheet.title, title);
	for (unsigned i = 0; i < count; i++) {
		ui_strset(&s->sheet.items[i], items[i]);
		s->sheet.marks[i] = marks ? marks[i] : (struct ui_sheet_mark){.icon = FW89_ICON_NONE};
	}
	s->sheet.count = count;
	s->sheet.focus = focus < count ? focus : 0;
	s->sheet.chosen = chosen;
	s->sheet.by_id = false;
	s->sheet.closed = NULL;
	open_overlay(s, UI_OV_SHEET);
}

void fw89_sheet(fw89_screen *s, const char *title, const char *const *items, unsigned count,
        unsigned focus, void (*chosen)(fw89_screen *s, int index)) {
	ui_sheet_marked(s, title, items, NULL, count, focus, chosen);
}

void fw89_dialog_show(fw89_screen *s, const struct fw89_dialog *d) {
	if (s->ov != UI_OV_NONE)
		ui_screen_overlay_close(s);
	struct fw89_dialog *c = &s->dialog.d;
	s->dialog.scroll = 0;
	*c = *d;
	c->title = ui_strdup(d->title);
	c->subject = ui_strdup(d->subject);
	c->subject_info = ui_strdup(d->subject_info);
	c->text = ui_strdup(d->text);
	c->accept_label = ui_strdup(d->accept_label);
	c->dismiss_label = ui_strdup(d->dismiss_label);
	open_overlay(s, UI_OV_DIALOG);
}

void fw89_progress_dialog_show(
        fw89_screen *s, uint16_t icon, const char *title, void (*cancelled)(fw89_screen *s)) {
	if (s->ov != UI_OV_NONE)
		ui_screen_overlay_close(s);
	s->progress.icon = icon;
	ui_strset(&s->progress.title, title);
	s->progress.percent = 0;
	s->progress.cancelled = cancelled;
	open_overlay(s, UI_OV_PROGRESS);
}

static bool same(const char *a, const char *b) {
	return (!a || !*a) ? (!b || !*b) : b && !strcmp(a, b);
}

void fw89_progress_update(
        fw89_screen *s, const char *item, const char *counts, unsigned percent, const char *bytes) {
	if (s->ov != UI_OV_PROGRESS)
		return;
	/* Polled callers (fw89_store_run, ten times a second) mostly repeat it: a rebuild costs a
	   redraw of the dialog, CPU the work it shows needs. */
	struct ui_progress_state *p = &s->progress;
	if (percent == p->percent && same(p->item, item) && same(p->counts, counts) &&
	        same(p->bytes, bytes))
		return;
	/* The same lines: changed in place, which redraws them alone. */
	bool in_place = s->obj && s->ovobj && p->item_l && !p->bytes == !bytes;
	ui_strset(&p->item, item);
	ui_strset(&p->counts, counts);
	ui_strset(&p->bytes, bytes);
	p->percent = percent;
	if (in_place) {
		char pct[16];
		snprintf(pct, sizeof(pct), "%u %%", percent);
		lv_label_set_text(p->item_l, item && *item ? item : "…");
		lv_obj_set_width(p->fill, fill_pct(percent));
		lv_label_set_text(p->counts_l, counts ? counts : "");
		lv_label_set_text(p->pct_l, pct);
		if (bytes)
			lv_label_set_text(p->bytes_l, bytes);
		ui_changed();
	} else if (s->obj) {
		ui_overlay_build(s);
	}
}

void fw89_progress_dialog_close(fw89_screen *s) {
	if (s->ov == UI_OV_PROGRESS)
		ui_screen_overlay_close(s);
}

void fw89_overlay_stay(fw89_screen *s) {
	s->ov_stays = true;
}

void ui_symbols_open(fw89_screen *s) {
	s->sym_focus = UI_SCREEN_W >= 240 ? mt_symbols_240.first : mt_symbols_132.first;
	s->sym_emoji = false;
	/* Not on one the field refuses: a phone number takes three of them. */
	const struct mt_symbol_table *t = UI_SCREEN_W >= 240 ? &mt_symbols_240 : &mt_symbols_132;
	const struct mt *m = input_mt(s);
	for (unsigned i = 0; m && i < t->count && !mt_symbol_allowed(m, t->sym[s->sym_focus]); i++)
		s->sym_focus = (s->sym_focus + 1) % t->count;
	open_overlay(s, UI_OV_SYMBOLS);
}

void fw89_options_menu_show(fw89_screen *s, const struct fw89_options_menu *menu) {
	if (!s || !menu || !menu->items || !menu->item_count || menu->item_count > UI_SHEET_MAX)
		return;
	const char *labels[UI_SHEET_MAX];
	char *owned[UI_SHEET_MAX] = {0};
	unsigned focus = 0;
	for (unsigned i = 0; i < menu->item_count; i++) {
		const struct fw89_menu_item *item = &menu->items[i];
		if (!item->label || (item->key_hint_count && !item->key_hints))
			goto done;
		for (unsigned j = 0; j < i; j++)
			if (item->id == menu->items[j].id)
				goto done;
		labels[i] = item->label;
		if (item->key_hint_count) {
			/* The overlay owns a copy and reuses it when scrolling or rebuilding. */
			size_t len = strlen(item->label);
			size_t cap = len + (size_t)item->key_hint_count * 9 + 1;
			char *label = owned[i] = lv_malloc(cap);
			if (!label)
				goto done;
			memcpy(label, item->label, len);
			for (unsigned k = 0; k < item->key_hint_count; k++) {
				const struct fw89_key_hint *hint = &item->key_hints[k];
				if (!hint->key || !*hint->key || strlen(hint->key) > 7 ||
				        strchr(hint->key, '\t'))
					goto done;
				label[len++] = '\t';
				if (hint->hold)
					label[len++] = '~';
				strcpy(label + len, hint->key);
				len += strlen(hint->key);
			}
			labels[i] = label;
		}
		if (item->id == menu->focused_id)
			focus = i;
	}
	fw89_sheet(s, menu->title, labels, menu->item_count, focus, menu->chosen);
	s->sheet.by_id = true;
	s->sheet.closed = menu->closed;
	for (unsigned i = 0; i < menu->item_count; i++)
		s->sheet.ids[i] = menu->items[i].id;
done:
	for (unsigned i = 0; i < menu->item_count; i++)
		if (owned[i])
			lv_free(owned[i]);
}

void fw89_progress_dialog_update(fw89_screen *s, const struct fw89_progress *progress) {
	if (s && progress)
		fw89_progress_update(s, progress->item, progress->count, progress->percent, progress->bytes);
}
