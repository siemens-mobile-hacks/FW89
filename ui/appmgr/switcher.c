/* SPDX-License-Identifier: MIT */
/*
 * The app switcher's looks (doc/ui/README.md, "Running apps and the switcher"): cards with a row of
 * numbered icons, or a list; the key hints; the question before the other apps are closed.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/settings.h>

#include "sdk_port.h"
#include "switcher.h"

#define THUMB_PCT (UI_SQUARE ? 28 : UI_DENSITY_COMPACT ? 40 : 45)
#define TILE      (UI_SQUARE ? 16 : UI_DENSITY_COMPACT ? 18 : 24)
#define TILE_GAP  (UI_DENSITY_COMPACT ? 5 : 6)
#define HINTS_H   (UI_TYPE_CAPTION_LINE + 1 + UI_SPACE_XS)

int32_t sw_thumb_w(void) {
	return (UI_SCREEN_W * THUMB_PCT + 50) / 100;
}

int32_t sw_thumb_h(void) {
	return (UI_SCREEN_H * THUMB_PCT + 50) / 100;
}

bool sw_closable(const struct sw_view *v, unsigned i) {
	if (i >= v->n || v->run[i] == v->idle || v->run[i]->pinned)
		return false;
	const fw89_screen *s = v->run[i]->top;
	return !s || s->ov != UI_OV_PROGRESS || s->progress.cancelled != sdk_store_progress_hidden;
}

static const char *name_of(const struct fw89_app *a) {
	return a->label[0] ? a->label : ui_tr(a->def->name);
}

/* NULL: its title is still in the language from before a change, which only its next build alters. */
static const char *title_of(const fw89_screen *s) {
	return s->title_data || s->title_lang == ui_lang_get() ? s->title : NULL;
}

/* The screen it is on; nothing on its main screen, which has its name. */
static const char *where(const struct fw89_app *a) {
	fw89_screen *t = ui_ussd_over(a) ? ui_ussd_screen() : a->top;
	if (t && t->ov == UI_OV_PROGRESS && t->progress.title)
		return t->progress.title;
	if (t && t->ov == UI_OV_DIALOG && t->dialog.d.title)
		return t->dialog.d.title;
	const char *at = !t ? NULL : t->def->switcher_subtitle ? t->def->switcher_subtitle(t) : title_of(t);
	return at && strcmp(at, name_of(a)) ? at : "";
}

static bool plays(const struct fw89_app *a) {
	return ui_status.playing > 0 && !strcmp(a->def->id, "music");
}

static void hint(lv_obj_t *row, const char *key, const char *text, enum ui_color key_c,
        enum ui_color text_c) {
	lv_obj_t *k = ui_keycap(row, key, false);
	if (lv_obj_get_index(k))
		lv_obj_set_style_margin_left(k, UI_SPACE_S, 0);
	lv_obj_set_style_border_color(k, ui_color(text_c), 0);
	lv_obj_set_style_text_color(lv_obj_get_child(k, 0), ui_color(key_c), 0);
	ui_label(row, UI_T_CAPTION, text_c, text);
}

/* The key hints: # closes the app in focus, * saves a screenshot of the screen under the switcher.
   While the screen is recorded, in their place, how to stop that: there is no room for all three.
   NULL when none applies. */
static lv_obj_t *hint_row(
        lv_obj_t *parent, const struct sw_view *v, enum ui_color key_c, enum ui_color text_c) {
	bool kill = sw_closable(v, v->focus);
	if (!kill && UI_SHELL_ONLY)
		return NULL;
	lv_obj_t *h = ui_row(parent, UI_SPACE_XS + 1);
	if (v->recording)
		hint(h, "0", ui_tr("screenrec.switcher_hint"), key_c, text_c);
	else if (kill)
		hint(h, "#", ui_tr("ui.switcher_kill"), key_c, text_c);
	if (!UI_SHELL_ONLY && !v->recording)
		hint(h, "*", ui_tr("shot.switcher_hint"), key_c, text_c);
	lv_obj_set_ignore_layout(h, true);
	return h;
}

/* Above the softkeys. */
static void hints(lv_obj_t *body, const struct sw_view *v) {
	lv_obj_t *h = hint_row(body, v, UI_C_TEXT, UI_C_TEXT2);
	if (h)
		lv_obj_align(h, LV_ALIGN_BOTTOM_MID, 0, -UI_SPACE_XS);
}

/* In place of the title and the counter, which leaves the square screen's body to the list. */
static void header_hints(fw89_screen *s, const struct sw_view *v) {
	lv_obj_t *h =
	        hint_row(s->header, v, UI_C_HEADER_FOREGROUND, UI_C_HEADER_SECONDARY_FOREGROUND);
	if (!h)
		return;
	lv_obj_set_hidden(lv_obj_get_child(s->header, 0), true);
	lv_obj_set_hidden(s->counter, true);
	lv_obj_align(h, LV_ALIGN_LEFT_MID, 0, 0);
}

/* --- Cards ------------------------------------------------------------------------------------ */

static void icon_tile(lv_obj_t *strip, const struct fw89_app *a, unsigned number, bool f) {
	lv_obj_t *tile = ui_box(strip);
	lv_obj_set_size(tile, TILE, TILE);
	lv_obj_set_style_radius(tile, UI_RADIUS_S, 0);
	ui_set_bg(tile, f ? UI_C_ACCENT_SOFT : UI_C_RAISED, LV_OPA_COVER);
	if (f) {
		lv_obj_set_style_outline_width(tile, UI_DENSITY_COMPACT ? 1 : 2, 0);
		lv_obj_set_style_outline_color(tile, ui_color(UI_C_BORDER_FOCUS), 0);
	}
	enum ui_color c = f ? UI_C_ACCENT_SECONDARY : UI_C_TEXT2;
	lv_obj_t *icon = ui_app_icon(tile, a->def->id, (unsigned)ui_icon_px(UI_IS_INLINE), c);
	if (!icon)
		icon = ui_icon_own(tile, a->def->icon | FW89_ICON_FILL, UI_IS_INLINE, c);
	lv_obj_align(icon, LV_ALIGN_TOP_RIGHT, -1, 1);
	if (number <= 9) {
		char text[2] = {(char)('0' + number)};
		lv_obj_t *n = ui_label(tile, UI_T_SMALL, f ? UI_C_TEXT : UI_C_TEXT2, text);
		lv_obj_align(n, LV_ALIGN_BOTTOM_LEFT, 1, UI_DENSITY_COMPACT ? 0 : 1);
	}
	if (plays(a)) {
		int32_t d = UI_DENSITY_COMPACT ? 5 : 7;
		lv_obj_t *dot = ui_box(tile);
		lv_obj_set_size(dot, d, d);
		lv_obj_set_style_radius(dot, d, 0);
		ui_set_bg(dot, UI_C_OK, LV_OPA_COVER);
		lv_obj_align(dot, LV_ALIGN_TOP_RIGHT, 0, 0);
	}
}

/* As many as fit, around the one in focus. */
static void strip(lv_obj_t *parent, const struct sw_view *v) {
	unsigned fit = (unsigned)((UI_SCREEN_W - 2 * UI_PAD + TILE_GAP) / (TILE + TILE_GAP));
	unsigned n = v->n < fit ? v->n : fit, first = 0;
	if (v->focus > n / 2)
		first = v->focus - n / 2;
	if (first > v->n - n)
		first = v->n - n;
	lv_obj_t *row = ui_row(parent, TILE_GAP);
	/* Room for the outline. */
	lv_obj_set_style_pad_all(row, 2, 0);
	lv_obj_set_style_margin_top(row, UI_SPACE_XS - 2, 0);
	for (unsigned i = first; i < first + n; i++)
		icon_tile(row, v->run[i], i + 1, i == v->focus);
}

static void cards(lv_obj_t *body, const struct sw_view *v) {
	int32_t tw = sw_thumb_w(), th = sw_thumb_h();
	const struct fw89_app *a = v->run[v->focus];
	lv_obj_t *c = ui_col(body, UI_DENSITY_COMPACT ? 0 : UI_SPACE_XS);
	lv_obj_set_size(c, UI_SCREEN_W, LV_PCT(100));
	lv_obj_t *cards = ui_box(c);
	lv_obj_set_size(cards, UI_SCREEN_W, th + 4);
	for (unsigned i = 0; i < v->n; i++) {
		bool f = i == v->focus;
		lv_obj_t *card = ui_box(cards);
		lv_obj_set_size(card, tw, th);
		lv_obj_set_pos(card,
		        UI_SCREEN_W / 2 - tw / 2 + ((int32_t)i - (int32_t)v->focus) * (tw + UI_SPACE_L), 2);
		lv_obj_set_style_radius(card, UI_RADIUS_M, 0);
		ui_set_bg(card, UI_C_BG, f ? LV_OPA_COVER : LV_OPA_50);
		lv_obj_set_style_outline_width(card, f ? 2 : 1, 0);
		lv_obj_set_style_outline_color(card, ui_color(f ? UI_C_BORDER_FOCUS : UI_C_LINE), 0);
		lv_obj_set_style_outline_opa(card, f ? LV_OPA_COVER : LV_OPA_50, 0);
		if (v->run[i]->thumb) {
			lv_obj_t *img = lv_image_create(card);
			lv_image_set_src(img, &v->run[i]->thumb_dsc);
			lv_obj_set_style_image_opa(img, f ? LV_OPA_COVER : LV_OPA_50, 0);
		}
	}
	lv_obj_t *nm = ui_col(c, 0);
	lv_obj_set_width(nm, UI_SCREEN_W);
	lv_obj_set_style_pad_hor(nm, UI_PAD, 0);
	lv_obj_t *line = ui_row(nm, UI_SPACE_XS);
	lv_obj_set_style_max_width(line, LV_PCT(100), 0);
	if (!ui_app_icon(line, a->def->id, (unsigned)ui_icon_px(UI_IS_INLINE), UI_C_ACCENT_SECONDARY))
		ui_icon_own(line, a->def->icon | FW89_ICON_FILL, UI_IS_INLINE, UI_C_ACCENT_SECONDARY);
	lv_label_set_long_mode(
	        ui_label(line, UI_T_BODY_STRONG, UI_C_TEXT, name_of(a)), LV_LABEL_LONG_MODE_DOTS);
	/* The compact screens have room for the name only. */
	if (!UI_DENSITY_COMPACT) {
		lv_obj_t *w = ui_label(nm, UI_T_CAPTION, UI_C_TEXT2, where(a));
		lv_obj_set_style_max_width(w, LV_PCT(100), 0);
		lv_label_set_long_mode(w, LV_LABEL_LONG_MODE_DOTS);
	}
	strip(c, v);
}

/* --- List ------------------------------------------------------------------------------------- */

/* The narrow screens need the whole row for the longest names: a number as wide as its digit and
   smaller gaps than other lists have. */
static int32_t number_w(void) {
	lv_point_t digit;
	lv_text_get_size(&digit, "8", ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return digit.x;
}

static void tighten(lv_obj_t *row) {
	lv_obj_set_style_pad_column(row, UI_SPACE_S, 0);
	lv_obj_set_width(lv_obj_get_child(row, 0), number_w());
}

/* Whether the place fits beside the whole name, on the square screen. */
static bool beside(const char *name, const char *at, bool playing) {
	lv_point_t n, w;
	/* The row's own columns (ui/widgets/row.c): the number, the icon, the name, the place. */
	int32_t taken = 2 * UI_PAD + number_w() + ui_icon_px(UI_IS_LIST) + UI_SCROLLBAR + 3 * UI_SPACE_S +
	                (playing ? UI_SPACE_S + ui_icon_px(UI_IS_INLINE) : 0);
	lv_text_get_size(&n, name, ui_font(UI_T_BODY), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	lv_text_get_size(&w, at, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return n.x + w.x + taken <= UI_SCREEN_W;
}

static void list(fw89_screen *s, lv_obj_t *body, const struct sw_view *v) {
	/* The square screen has no room for a second line, nor for the hints below the list. */
	const int32_t h = UI_SQUARE ? ui_line(UI_T_BODY) + 1
	                            : ui_line(UI_T_BODY) + ui_line(UI_T_CAPTION) + (UI_DENSITY_COMPACT ? 1 : 4);
	const int32_t room = ui_body_height(s) - (UI_SQUARE ? 0 : HINTS_H);
	const unsigned fit = (unsigned)(room / h), n = v->n < fit ? v->n : fit;
	unsigned first = v->focus > n / 2 ? v->focus - n / 2 : 0;
	if (first > v->n - n)
		first = v->n - n;
	for (unsigned i = first; i < first + n; i++) {
		const struct fw89_app *a = v->run[i];
		bool f = i == v->focus;
		char number[2] = {i < 9 ? (char)('1' + i) : 0};
		const char *at = where(a);
		struct fw89_row r = {.kind = UI_SQUARE ? FW89_ROW_SINGLE : FW89_ROW_DOUBLE,
		        .icon = a->def->icon | FW89_ICON_FILL,
		        .app_id = a->def->id,
		        .number = number,
		        .label = name_of(a),
		        .usage_per_mille = -1};
		if (at[0] && !UI_SQUARE) {
			r.second_line = at;
		} else if (at[0] && beside(r.label, at, plays(a))) {
			r.tail = FW89_ROW_TAIL_VALUE;
			r.value = at;
		}
		lv_obj_t *row = ui_row_create(body, &r, f, false);
		if (UI_DENSITY_COMPACT)
			tighten(row);
		lv_obj_set_height(row, h);
		lv_obj_set_pos(row, 0, (int32_t)(i - first) * h);
		if (plays(a))
			ui_icon(row, FW89_ICON_PLAY | FW89_ICON_FILL, UI_IS_INLINE,
			        f ? UI_C_LIST_SELECTION_ICON : UI_C_OK);
	}
	if (v->n > n) {
		int32_t full = (int32_t)n * h;
		lv_obj_t *track = ui_box(body);
		lv_obj_set_size(track, UI_SCROLLBAR, full);
		lv_obj_align(track, LV_ALIGN_TOP_RIGHT, 0, 0);
		ui_set_bg(track, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
		lv_obj_t *thumb = ui_box(track);
		lv_obj_set_size(thumb, UI_SCROLLBAR, full * (int32_t)n / (int32_t)v->n);
		lv_obj_set_y(thumb, full * (int32_t)first / (int32_t)v->n);
		ui_set_bg(thumb, UI_C_SCROLLBAR_THUMB, LV_OPA_COVER);
	}
}

void sw_view_build(fw89_screen *s, lv_obj_t *body, const struct sw_view *v) {
	int32_t as_list = UI_DENSITY_COMPACT;
	char buf[16];
	if (v->n > 1 && s->counter) {
		snprintf(buf, sizeof(buf), "%u/%u", v->focus + 1, v->n);
		lv_label_set_text(s->counter, buf);
		lv_obj_set_hidden(s->counter, false);
	}
	fw89_system_setting_get(FW89_SYSTEM_SETTING_SWITCHER_LIST, &as_list);
	if (as_list)
		list(s, body, v);
	else
		cards(body, v);
	if (as_list && UI_SQUARE && s->header)
		header_hints(s, v);
	else
		hints(body, v);
}

/* --- Closing the others ----------------------------------------------------------------------- */

void sw_ask_others(
        fw89_screen *s, const struct sw_view *v, void (*done)(fw89_screen *s, bool yes)) {
	static char names[512], text[700];
	char title[96], format[160];
	unsigned n = 0, at = 0;
	bool music = false;
	names[0] = 0;
	for (unsigned i = 0; i < v->n; i++)
		n += i != v->focus && sw_closable(v, i);
	if (!n)
		return;
	for (unsigned i = 0; i < v->n; i++) {
		if (i == v->focus || !sw_closable(v, i))
			continue;
		size_t used = strlen(names);
		snprintf(names + used, sizeof(names) - used, "%s%s",
		        !at           ? ""
		        : at == n - 1 ? ui_tr("ui.close_and")
		                      : ", ",
		        name_of(v->run[i]));
		at++;
		music |= plays(v->run[i]);
	}
	ui_trn("ui.close_others_n", (long)n, title, sizeof(title));
	ui_trn("ui.close_names_n", (long)n, format, sizeof(format));
	const char *mark = strstr(format, "{names}");
	snprintf(text, sizeof(text), "%.*s%s%s%s%s", mark ? (int)(mark - format) : 0, format, names,
	        mark ? mark + 7 : "", music ? " " : "", music ? ui_tr("ui.close_music") : "");
	struct fw89_dialog d = {.icon = FW89_ICON_CARDS,
	        .tone = FW89_DIALOG_WARNING,
	        .title = title,
	        .text = text,
	        .accept_label = ui_tr("ui.close"),
	        .dismiss_label = ui_tr("ui.cancel"),
	        .answered = done};
	fw89_dialog_show(s, &d);
}
