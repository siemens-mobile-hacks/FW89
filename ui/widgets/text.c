/* SPDX-License-Identifier: MIT */
/*
 * Text view (licence texts; the mockups' .lt) and the empty state (.empty).
 */
#include <string.h>
#include <fw89/system/market_ui.h>

#include "ui/core.h"

/* A label longer than this is cut at its next line end. LVGL measures a label from its top for
 * every redraw: one label for the whole system log took 175 ms per key at its end. */
#define PART_BYTES 400u
/* A descender can reach below its line, where a label clips it: the parts overlap by this much. */
#define OVERHANG 2

struct text_w {
	lv_obj_t *area, *text, *thumb;
	int32_t height, width; /* of the text */
	enum ui_type font;
};

static void place(fw89_screen *s) {
	struct text_w *w = s->widget;
	int32_t vh = ui_body_height(s), max = w->height - vh;
	if (s->text_scroll > max)
		s->text_scroll = max;
	if (s->text_scroll < 0)
		s->text_scroll = 0;
	int32_t hmax = s->text_nowrap ? w->width - UI_SCREEN_W : 0;
	if (s->text_hscroll > hmax)
		s->text_hscroll = hmax;
	if (s->text_hscroll < 0)
		s->text_hscroll = 0;
	lv_obj_set_pos(w->text, -s->text_hscroll, -s->text_scroll);
	if (w->thumb) {
		int32_t th = (vh * vh + w->height / 2) / w->height;
		if (th < 8)
			th = 8;
		lv_obj_set_height(w->thumb, th);
		lv_obj_set_y(w->thumb, max > 0 ? ((vh - th) * s->text_scroll + max / 2) / max : 0);
	}
}

/* Headings are parts of their own. */
static void add_parts(lv_obj_t *box, enum ui_type font, const char *text, bool nowrap, bool headings) {
	for (const char *end; text; text = end) {
		size_t n = strlen(text);
		const bool heading = headings && *text == FW89_TEXT_VIEW_HEADING[0];
		end = heading ? strchr(text, '\n') : n > PART_BYTES ? strchr(text + PART_BYTES, '\n') : NULL;
		if (headings && !heading) {
			const char *next = strstr(text, "\n" FW89_TEXT_VIEW_HEADING);
			if (next && (!end || next < end))
				end = next;
		}
		if (end)
			n = (size_t)(end++ - text);
		lv_obj_t *label = ui_label(box, font, heading ? UI_C_ACCENT_SECONDARY : UI_C_TEXT2, NULL);
		lv_label_set_text_fmt(label, "%.*s", (int)n - heading, text + heading);
		if (heading)
			lv_obj_set_style_pad_top(label, UI_SPACE_XS, 0);
		if (nowrap) {
			lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
			lv_obj_set_size(label, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		} else {
			ui_label_wrap(label, 0);
			lv_obj_set_width(label, LV_PCT(100));
		}
	}
}

static void on_delete(lv_event_t *e) {
	lv_free(lv_event_get_user_data(e));
}

static void thumbnails(lv_obj_t *text, const struct fw89_gallery *gallery) {
	unsigned slots = UI_SCREEN_W < 200 ? 2 : 3;
	unsigned first = gallery->selected / slots * slots;
	lv_obj_t *row = ui_row(text, UI_SPACE_S);
	lv_obj_set_size(row, LV_PCT(100), 78);
	for (unsigned i = first; i < gallery->count && i < first + slots; i++) {
		lv_obj_t *box = ui_box(row);
		lv_obj_set_size(box, 54, 70);
		ui_set_bg(box, UI_C_RAISED, LV_OPA_COVER);
		lv_obj_set_style_border_width(box, i == gallery->selected ? 2 : 0, 0);
		lv_obj_set_style_border_color(box, ui_color(UI_C_HEADER_BADGE_BACKGROUND), 0);
		const struct fw89_thumbnail *pic = gallery->pictures[i];
		if (pic)
			ui_rgb565(box, pic->pixels, pic->w, pic->h);
		else
			lv_obj_center(ui_icon(box, FW89_ICON_IMAGE, UI_IS_LIST, UI_C_TEXT2));
	}
}

void ui_textview_build(fw89_screen *s, const char *text) {
	struct text_w *w = lv_malloc_zeroed(sizeof(*w));
	LV_ASSERT_MALLOC(w);
	s->widget = w;
	lv_obj_t *area = w->area = ui_box(s->bodyobj);
	lv_obj_set_size(area, UI_SCREEN_W, ui_body_height(s));
	lv_obj_add_event_cb(area, on_delete, LV_EVENT_DELETE, w);
	w->font = s->text_small ? UI_T_SMALL : UI_T_CAPTION;
	w->text = ui_col(area, -OVERHANG);
	/* Unwrapped parts are as wide as their longest line. */
	lv_obj_set_flex_align(w->text, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_size(w->text, s->text_nowrap ? LV_SIZE_CONTENT : UI_SCREEN_W, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_left(w->text, UI_PAD, 0);
	/* fw89_textview_dense(): four 32-bit words and a label fit the 240 px screens. */
	const bool dense = s->text_small && !s->text_log;
	lv_obj_set_style_pad_right(w->text, (dense ? UI_SPACE_XS : UI_PAD + 2) + UI_SCROLLBAR, 0);
	lv_obj_set_style_pad_top(w->text, UI_SPACE_S, 0);
	lv_obj_set_style_pad_bottom(w->text, UI_SPACE_S - OVERHANG, 0);
	add_parts(w->text, w->font, text ? text : "", s->text_nowrap, dense);
	lv_obj_update_layout(w->text);
	for (uint32_t i = 0; i < lv_obj_get_child_count(w->text); i++) {
		lv_obj_t *label = lv_obj_get_child(w->text, (int32_t)i);
		lv_obj_set_height(label, lv_obj_get_height(label) + OVERHANG);
	}
	if (s->gallery)
		thumbnails(w->text, s->gallery);
	lv_obj_update_layout(w->text);
	w->height = lv_obj_get_height(w->text);
	w->width = lv_obj_get_width(w->text);
	if (w->height > ui_body_height(s)) {
		lv_obj_t *bar = ui_box(area);
		lv_obj_set_size(bar, UI_SCROLLBAR, ui_body_height(s));
		lv_obj_align(bar, LV_ALIGN_TOP_RIGHT, -1, 0);
		lv_obj_set_style_radius(bar, 2, 0);
		ui_set_bg(bar, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
		w->thumb = ui_box(bar);
		lv_obj_set_width(w->thumb, UI_SCROLLBAR);
		lv_obj_set_style_radius(w->thumb, 2, 0);
		ui_set_bg(w->thumb, UI_C_SCROLLBAR_THUMB, LV_OPA_COVER);
	}
	if (s->text_log)
		s->text_scroll = w->height;
	place(s);
}

/* The top line stays where it is, or the end if that was on the screen. */
void ui_textview_rewrap(fw89_screen *s) {
	struct text_w *w = s->widget;
	int32_t max = w->height - ui_body_height(s);
	bool end = s->text_scroll >= max && (max > 0 || s->text_log);
	uint32_t part = 0, letter = 0;
	for (uint32_t n = lv_obj_get_child_count(w->text); part < n; part++) {
		lv_obj_t *label = lv_obj_get_child(w->text, (int32_t)part);
		int32_t y = s->text_scroll - lv_obj_get_y(label);
		if (y < lv_obj_get_height(label) - OVERHANG || part + 1 == n) {
			lv_point_t at = {0, y > 0 ? y : 0};
			letter = lv_label_get_letter_on(label, &at, false);
			break;
		}
	}
	bool top = s->text_scroll == 0;
	lv_obj_delete(w->area);
	s->text_hscroll = 0;
	ui_textview_build(s, s->text);
	w = s->widget;
	lv_obj_t *label = lv_obj_get_child(w->text, (int32_t)part);
	if (end) {
		s->text_scroll = w->height;
	} else if (top) {
		s->text_scroll = 0;
	} else if (label) {
		lv_point_t at;
		lv_label_get_letter_pos(label, letter, &at);
		s->text_scroll = lv_obj_get_y(label) + at.y;
	}
	place(s);
}

bool ui_textview_key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	int32_t line = ui_line(((struct text_w *)s->widget)->font), step = 3 * line;
	int32_t page = ui_body_height(s) / line * line;
	int digit = fw89_key_digit(k);
	if (digit == 3)
		s->text_scroll -= page;
	else if (digit == 9)
		s->text_scroll += page;
	else if (s->text_nowrap && k->role == FW89_KEY_ROLE_LEFT)
		s->text_hscroll -= UI_SCREEN_W / 3;
	else if (s->text_nowrap && k->role == FW89_KEY_ROLE_RIGHT)
		s->text_hscroll += UI_SCREEN_W / 3;
	else if (k->role == FW89_KEY_ROLE_UP)
		s->text_scroll -= step;
	else if (k->role == FW89_KEY_ROLE_DOWN)
		s->text_scroll += step;
	else
		return false;
	place(s);
	return true;
}

void ui_empty_build(lv_obj_t *parent, uint16_t icon, const char *line, const char *hint) {
	lv_obj_t *c = ui_col(parent, UI_SQUARE ? UI_SPACE_XS : UI_SPACE_S);
	lv_obj_set_size(c, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_pad_hor(c, UI_SQUARE ? UI_PAD : UI_SPACE_XL, 0);
	lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_t *i = ui_icon(c, icon, UI_SQUARE ? UI_IS_MENU : UI_IS_HERO, UI_C_TEXT3);
	lv_obj_t *l = ui_label(c, UI_T_BODY_STRONG, UI_C_TEXT, line);
	ui_label_wrap(l, 0);
	lv_obj_set_width(l, LV_PCT(100));
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	if (hint) {
		lv_obj_t *h = ui_label(c, UI_T_CAPTION, UI_C_TEXT2, hint);
		ui_label_wrap(h, 0);
		lv_obj_set_width(h, LV_PCT(100));
		lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_update_layout(c);
		int32_t texts = lv_obj_get_height(l) + UI_SPACE_XS + lv_obj_get_height(h);
		/* On a square screen a long hint takes the picture's place. */
		if (UI_SQUARE && texts + UI_SPACE_XS + lv_obj_get_height(i) > lv_obj_get_height(c))
			lv_obj_set_hidden(i, true);
	}
}
