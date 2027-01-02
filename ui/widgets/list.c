/* SPDX-License-Identifier: MIT */
/*
 * The list body (doc/ui/README.md, "Lists"): only the rows on screen exist as objects. Lists wrap
 * around at both ends and scroll by whole rows, keeping the focused row in view the way the
 * mockups' keepVis does; a scroll bar and the header's position counter appear when the rows
 * don't fit. A step keeps the row objects it can: it moves them, makes the rows that come into
 * view and remakes only the two whose focus changed.
 */
#include <stdio.h>
#include <string.h>

#include "ui/core.h"

struct list_w {
	lv_obj_t *area, *rows_parent, *bar, *thumb;
	int32_t *tops; /* row tops, count + 1 entries (the last is the total height) */
	uint8_t *kinds;
	lv_obj_t **rows;     /* the row objects that exist, by row */
	uint64_t *sums;      /* what each existing row was made from (row_sum) */
	unsigned count;      /* the rows measured */
	unsigned first, end; /* previous visible range for fixed-height lists */
	unsigned focus;      /* the focused row they were made with */
	int32_t scroll;      /* last drawn offset */
};

/* The rows' area: the body less the path line and the icon packs' preview. */
static int32_t view_h(const fw89_screen *s) {
	return ui_body_height(s) - (s->list_path ? UI_BAR_PATH : 0) - ui_icon_preview_height(s);
}

static void fill(fw89_screen *s, unsigned i, struct fw89_row *r) {
	memset(r, 0, sizeof(*r));
	r->icon = FW89_ICON_NONE;
	r->usage_per_mille = -1;
	r->kind = (uint8_t)(s->list.kind >= 0 ? s->list.kind : FW89_ROW_SINGLE);
	s->list.row(s, i, r);
}

/* FNV-1a, 64 bits, over everything a row is made from (its picture's pixels too: a refresh may
   bring a picture decoded into the same buffer). */
static uint64_t mix(uint64_t h, const void *p, size_t n) {
	const uint8_t *b = p;
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * 0x100000001B3ull;
	return h;
}

static uint64_t mix_str(uint64_t h, const char *t) {
	if (!t)
		return mix(h, "\xff", 1);
	return mix(h, t, strlen(t) + 1);
}

static uint64_t row_sum(const struct fw89_row *r) {
	uint64_t h = 0xCBF29CE484222325ull;
	uint8_t b[] = {r->kind, r->tail, r->dimmed, r->label_scrolls, r->second_line_scrolls,
	        r->second_line_dimmed, r->hold_line_dimmed, r->second_line_large, r->accent_icon,
	        r->icon_as_wide_as_image, r->on, r->slider_level, r->slider_max};
	h = mix(h, b, sizeof(b));
	h = mix(h, &r->icon, sizeof(r->icon));
	h = mix(h, &r->usage_per_mille, sizeof(r->usage_per_mille));
	h = mix_str(h, r->number);
	h = mix_str(h, r->label);
	h = mix_str(h, r->second_line);
	h = mix_str(h, r->value);
	h = mix_str(h, r->app_id);
	h = mix(h, &r->image, sizeof(r->image));
	h = mix(h, &r->image_width, sizeof(r->image_width));
	h = mix(h, &r->image_height, sizeof(r->image_height));
	if (r->image)
		h = mix(h, r->image, (size_t)r->image_width * r->image_height * sizeof(uint16_t));
	return h;
}

static void measure(fw89_screen *s, struct list_w *w) {
	unsigned n = s->list.count;
	lv_free(w->tops);
	lv_free(w->kinds);
	lv_free(w->rows);
	lv_free(w->sums);
	w->tops = lv_malloc(sizeof(int32_t) * (n + 1));
	w->kinds = lv_malloc(n ? n : 1);
	w->rows = lv_malloc_zeroed(sizeof(lv_obj_t *) * (n ? n : 1));
	w->sums = lv_malloc(sizeof(uint64_t) * (n ? n : 1));
	LV_ASSERT_MALLOC(w->tops);
	LV_ASSERT_MALLOC(w->kinds);
	LV_ASSERT_MALLOC(w->rows);
	LV_ASSERT_MALLOC(w->sums);
	w->count = n;
	lv_obj_clean(w->area);
	w->bar = w->thumb = NULL;
	w->first = w->end = 0;
	int32_t y = 0;
	for (unsigned i = 0; i < n; i++) {
		w->tops[i] = y;
		if (s->list.kind >= 0) {
			w->kinds[i] = (uint8_t)s->list.kind;
			y += ui_row_height(w->kinds[i]);
		} else {
			struct fw89_row r;
			fill(s, i, &r);
			w->kinds[i] = r.kind;
			y += ui_row_height_of(&r);
		}
	}
	w->tops[n] = y;
	w->rows_parent = w->area;
	/* New rows used to cover the scrollbar. Moving it back to the front
	 * invalidates the whole list in LVGL. Keep it above a stable row layer
	 * so a focus change only redraws the old and new rows on the slow DIF. */
	if (y > view_h(s)) {
		w->rows_parent = ui_box(w->area);
		lv_obj_set_size(w->rows_parent, UI_SCREEN_W, view_h(s));
	}
}

/* Whether the list still has the rows it was measured with, kind for kind: then a refresh keeps
   the row objects whose content is the same. */
static bool same_layout(fw89_screen *s, const struct list_w *w) {
	if (!w->tops || w->count != s->list.count)
		return false;
	for (unsigned i = 0; i < w->count; i++) {
		uint8_t kind = (uint8_t)s->list.kind;
		if (s->list.kind < 0) {
			struct fw89_row r;
			fill(s, i, &r);
			kind = r.kind;
		}
		if (kind != w->kinds[i])
			return false;
	}
	return true;
}

static bool focusable(const struct list_w *w, unsigned i) {
	return w->kinds[i] != FW89_ROW_SECTION && w->kinds[i] != FW89_ROW_NOTE;
}

static int first_focusable(const fw89_screen *s, const struct list_w *w) {
	for (unsigned i = 0; i < s->list.count; i++)
		if (focusable(w, i))
			return (int)i;
	return -1;
}

static void keep_visible(fw89_screen *s, struct list_w *w) {
	int32_t vh = view_h(s), sc = s->list.scroll, total = w->tops[s->list.count];
	unsigned f = s->list.focus;
	if (s->list.count == 0) {
		s->list.scroll = 0;
		return;
	}
	int32_t t = w->tops[f], b = w->tops[f + 1];
	if (t < sc)
		sc = t;
	if (b > sc + vh) {
		unsigned first = f;
		while (first && w->tops[first - 1] >= b - vh)
			first--;
		sc = w->tops[first];
	}
	if (f > 0 && w->kinds[f - 1] == FW89_ROW_SECTION && w->tops[f - 1] < sc &&
	        b - w->tops[f - 1] <= vh)
		sc = w->tops[f - 1];
	if ((int)f == first_focusable(s, w)) /* with all of the text above it that fits */
		sc = b > vh ? b - vh : 0;
	if (sc > total - vh)
		sc = total - vh;
	if (sc < 0)
		sc = 0;
	s->list.scroll = sc;
}

static void counter(fw89_screen *s, const struct list_w *w) {
	if (!s->counter)
		return;
	unsigned pos = 0, n = 0;
	if (s->list.kind >= 0 && s->list.kind != FW89_ROW_SECTION) {
		n = s->list.count;
		pos = s->list.focus + 1;
	} else {
		for (unsigned i = 0; i < s->list.count; i++) {
			if (!focusable(w, i))
				continue;
			n++;
			if (i == s->list.focus)
				pos = n;
		}
	}
	if (w->tops[s->list.count] <= view_h(s) || !pos) {
		lv_obj_set_hidden(s->counter, true);
		return;
	}
	char buf[16];
	snprintf(buf, sizeof(buf), "%u/%u", pos, n);
	/* A title that fits without a counter may not beside it. */
	if (UI_DENSITY_COMPACT && s->header && s->title && !s->tabs) {
		lv_obj_t *title = lv_obj_get_child(s->header, 0);
		lv_point_t name, count;
		lv_text_get_size(
		        &name, s->title, ui_font(UI_T_TITLE), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		lv_text_get_size(&count, buf, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		int room = UI_SCREEN_W - 2 * lv_obj_get_style_pad_left(s->header, 0) -
		           lv_obj_get_style_pad_column(s->header, 0) - count.x;
		if (s->drive_strip && !s->list.scroll)
			room -= lv_obj_get_width(s->drive_strip) + lv_obj_get_style_pad_column(s->header, 0);
		bool beside = true;
		if (s->pill && *s->pill) {
			lv_point_t small, pill;
			lv_text_get_size(&small, s->title, ui_font(UI_T_CAPTION_STRONG), 0, 0, LV_COORD_MAX,
			        LV_TEXT_FLAG_NONE);
			lv_text_get_size(&pill, s->pill, ui_font(UI_T_CAPTION_STRONG), 0, 0, LV_COORD_MAX,
			        LV_TEXT_FLAG_NONE);
			room -= pill.x + 2 * lv_obj_get_style_pad_left(lv_obj_get_child(s->header, -1), 0) +
			        lv_obj_get_style_pad_column(s->header, 0);
			beside = small.x <= room;
		}
		enum ui_type type = beside && name.x > room ? UI_T_CAPTION_STRONG : UI_T_TITLE;
		/* LVGL redraws the title even when nothing changes. */
		if (lv_obj_get_style_text_font(title, 0) != ui_font(type) ||
		        lv_obj_get_style_height(title, 0) != ui_line(type)) {
			lv_obj_set_style_text_font(title, ui_font(type), 0);
			lv_obj_set_height(title, ui_line(type));
		}
		if (!beside) { /* the title is worth more */
			lv_obj_set_hidden(s->counter, true);
			return;
		}
	}
	lv_label_set_text(s->counter, buf);
	lv_obj_set_hidden(s->counter, false);
	if (s->tabs) { /* long ones leave no room for it */
		lv_point_t need;
		lv_text_get_size(&need, buf, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		lv_obj_update_layout(s->counter);
		if (lv_obj_get_content_width(s->counter) < need.x)
			lv_obj_set_hidden(s->counter, true);
	}
}

static void draw(fw89_screen *s, struct list_w *w) {
	int32_t vh = view_h(s), sc = s->list.scroll, total = w->tops[s->list.count];
	if (s->drive_strip)
		lv_obj_set_hidden(s->drive_strip, sc != 0);
	/* Scrolling changes the whole viewport. Lay out the new rows together,
	   leaving ordinary cursor moves as partial updates. */
	lv_display_t *d = lv_obj_get_display(w->area);
	bool scrolling = sc != w->scroll && lv_display_is_invalidation_enabled(d);
	if (scrolling) {
		lv_obj_update_layout(w->area);
		lv_display_enable_invalidation(d, false);
	}
	unsigned focus = s->list.focus;
	unsigned first = 0, end = s->list.count;
	if (end && s->list.kind >= 0 && !ui_static_launcher(s)) {
		int32_t height = w->tops[1];
		first = (unsigned)(sc / height);
		if (sc + vh < total)
			end = (unsigned)((sc + vh + height - 1) / height);
		/* Wrapping between the first and last entry must not walk the folder. */
		for (unsigned i = w->first; i < w->end; i++) {
			if ((i < first || i >= end) && w->rows[i]) {
				lv_obj_delete(w->rows[i]);
				w->rows[i] = NULL;
			}
		}
		w->first = first;
		w->end = end;
	}
	for (unsigned i = first; i < end; i++) {
		bool shown = w->tops[i + 1] > sc && w->tops[i] < sc + vh;
		bool stale = focus != w->focus && (i == focus || i == w->focus);
#if defined(FW89_SGOLD_SHELL) || (defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT))
		/* The SGOLD launcher is bounded by APP_MAX and its labels and icons
		 * are static for the life of this screen. A rebuild or list mutation
		 * calls measure(), which destroys all retained rows. */
		if (s->list.kind == FW89_ROW_MENU && w->rows[i] && ui_static_launcher(s)) {
			if (stale && ui_menu_recolor(w->rows[i], i == focus))
				stale = false;
			if (!stale) {
				lv_obj_set_hidden(w->rows[i], !shown);
				if (!shown)
					continue;
			}
		}
#endif
		if (w->rows[i] && shown && stale) {
			struct fw89_row r;
			fill(s, i, &r);
			r.kind = w->kinds[i];
			if (row_sum(&r) == w->sums[i] &&
			        ui_row_refocus(w->rows[i], i == focus && focusable(w, i)))
				stale = false;
		}
		if (w->rows[i] && (!shown || stale)) {
			lv_obj_delete(w->rows[i]);
			w->rows[i] = NULL;
		}
		if (!shown)
			continue;
		if (!w->rows[i]) {
			struct fw89_row r;
			fill(s, i, &r);
			r.kind = w->kinds[i];
			w->rows[i] = ui_row_create_at(
			        w->rows_parent, &r, i == focus && focusable(w, i), false, 0, w->tops[i] - sc);
			w->sums[i] = row_sum(&r);
		} else if (sc != w->scroll) {
			lv_obj_set_pos(w->rows[i], 0, w->tops[i] - sc);
		}
	}
	w->focus = focus;
	if (total > vh) {
		int32_t th = (vh * vh + total / 2) / total;
		if (th < 8)
			th = 8;
		if (!w->bar) {
			w->bar = ui_box(w->area);
			lv_obj_set_size(w->bar, UI_SCROLLBAR, vh);
			lv_obj_align(w->bar, LV_ALIGN_TOP_RIGHT, -1, 0);
			lv_obj_set_style_radius(w->bar, 2, 0);
			ui_set_bg(w->bar, UI_C_SCROLLBAR_TRACK, LV_OPA_COVER);
			w->thumb = ui_box(w->bar);
			lv_obj_set_size(w->thumb, UI_SCROLLBAR, th);
			lv_obj_set_style_radius(w->thumb, 2, 0);
			ui_set_bg(w->thumb, UI_C_SCROLLBAR_THUMB, LV_OPA_COVER);
		}
		lv_obj_set_pos(w->thumb, 0, ((vh - th) * sc + (total - vh) / 2) / (total - vh));
	}
	w->scroll = sc;
	if (scrolling) {
		lv_obj_update_layout(w->area);
		lv_display_enable_invalidation(d, true);
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
		/* The S66 takes about 20 ms to send the rows. Start DMA on the
		 * upper half while LVGL draws the lower half into its other buffer. */
		lv_area_t area;
		lv_obj_get_coords(w->area, &area);
		int32_t bottom = area.y2;
		area.y2 = (area.y1 + bottom) / 2;
		lv_obj_invalidate_area(w->area, &area);
		area.y1 = area.y2 + 1;
		area.y2 = bottom;
		lv_obj_invalidate_area(w->area, &area);
#else
		lv_obj_invalidate(w->area);
#endif
	}
	counter(s, w);
	ui_icon_preview_follow(s);
}

static void on_delete(lv_event_t *e) {
	struct list_w *w = lv_event_get_user_data(e);
	lv_free(w->tops);
	lv_free(w->kinds);
	lv_free(w->rows);
	lv_free(w->sums);
	lv_free(w);
}

/* Folder paths and the Store query occupy the same strip above the rows. */
void ui_list_path(fw89_screen *s) {
	lv_obj_t *line = ui_row(s->bodyobj, UI_SPACE_S);
	lv_obj_set_size(line, UI_SCREEN_W, UI_BAR_PATH);
	lv_obj_set_style_pad_hor(line, UI_PAD, 0);
	ui_set_bg(line, UI_C_SURFACE, LV_OPA_COVER);
	ui_icon(line,
	        s->tabs ? FW89_ICON_MAGNIFYING_GLASS_PLUS : FW89_ICON_FOLDER_OPEN | FW89_ICON_FILL,
	        UI_IS_INLINE, s->tabs ? UI_C_ACCENT_SECONDARY : UI_C_TEXT2);
	lv_obj_t *l = ui_label(line, UI_T_CAPTION, UI_C_TEXT2, s->list_path);
	lv_obj_set_flex_grow(l, 1);
	if (s->tabs) {
		ui_keycap(line, "#", false);
		ui_label(line, UI_T_CAPTION, UI_C_TEXT2, ui_tr("ui.clear"));
		ui_label_data(l, true);
	}
}

void ui_list_build(fw89_screen *s) {
	struct list_w *w = lv_malloc_zeroed(sizeof(*w));
	LV_ASSERT_MALLOC(w);
	if (s->list_path)
		ui_list_path(s);
	w->area = ui_box(s->bodyobj);
	lv_obj_set_size(w->area, UI_SCREEN_W, view_h(s));
	lv_obj_set_y(w->area, s->list_path ? UI_BAR_PATH : 0);
	lv_obj_add_event_cb(w->area, on_delete, LV_EVENT_DELETE, w);
	s->widget = w;
	ui_icon_preview_build(s);
	ui_list_redraw(s);
}

void ui_list_redraw(fw89_screen *s) {
	struct list_w *w = s->widget;
	if (!w || s->body != UI_BODY_LIST)
		return;
	if (same_layout(s, w)) {
		for (unsigned i = 0; i < w->count; i++) {
			if (!w->rows[i])
				continue;
			struct fw89_row r;
			fill(s, i, &r);
			r.kind = w->kinds[i];
			if (row_sum(&r) != w->sums[i]) {
				lv_obj_delete(w->rows[i]);
				w->rows[i] = NULL;
			}
		}
	} else {
		measure(s, w);
	}
	if (s->list.focus >= s->list.count)
		s->list.focus = s->list.count ? s->list.count - 1 : 0;
	if (s->list.count && !focusable(w, s->list.focus)) {
		int f = first_focusable(s, w);
		s->list.focus = f < 0 ? 0 : (unsigned)f;
	}
	keep_visible(s, w);
	draw(s, w);
}

/* A text above the first row that is too long for the screen: Up reads it, Down comes back. */
static bool read_above(fw89_screen *s, struct list_w *w, int dir) {
	int32_t vh = view_h(s), sc = s->list.scroll;
	if ((int)s->list.focus != first_focusable(s, w))
		return false;
	int32_t rest = w->tops[s->list.focus + 1] - vh - sc;
	if (dir < 0 ? sc <= 0 : rest <= 0)
		return false;
	s->list.scroll = dir < 0 ? LV_MAX(sc - vh, 0) : sc + LV_MIN(rest, vh);
	draw(s, w);
	return true;
}

static void move(fw89_screen *s, struct list_w *w, int dir) {
	if (read_above(s, w, dir))
		return;
	unsigned n = s->list.count, f = s->list.focus;
	for (unsigned tries = 0; tries < n; tries++) {
		f = (f + n + (unsigned)dir) % n;
		if (focusable(w, f))
			break;
	}
	s->list.focus = f;
	keep_visible(s, w);
	draw(s, w);
}

bool ui_list_key(fw89_screen *s, const struct fw89_key *k) {
	struct list_w *w = s->widget;
	if (!w || !s->list.count || (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT))
		return false;
	int d = fw89_key_digit(k);
	switch (k->role) {
		case FW89_KEY_ROLE_UP:
			move(s, w, -1);
			return true;
		case FW89_KEY_ROLE_DOWN:
			move(s, w, 1);
			return true;
		case FW89_KEY_ROLE_CENTER:
			if (k->type != FW89_KEY_PRESS || !s->def->row_chosen || !focusable(w, s->list.focus))
				return false;
			s->def->row_chosen(s, s->list.focus);
			return true;
		default:
			break;
	}
	if (d >= 1 && s->list.digits && k->type == FW89_KEY_PRESS) {
		unsigned n = 0;
		for (unsigned i = 0; i < s->list.count; i++) {
			if (!focusable(w, i) || ++n != (unsigned)d)
				continue;
			s->list.focus = i;
			keep_visible(s, w);
			draw(s, w);
			if (s->def->row_chosen)
				s->def->row_chosen(s, i);
			return true;
		}
	}
	return false;
}
