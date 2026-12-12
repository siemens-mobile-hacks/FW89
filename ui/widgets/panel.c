/* SPDX-License-Identifier: MIT */
/*
 * Panels (fw89/ui.h): a free layout of boxes, text, icons, images and bars. build() records the
 * elements (fw89_el_*); ui_panel_build() makes their objects in one pass, since a parent is always
 * recorded before its elements. The setters change the record and, while the screen is in front,
 * the object.
 */
#include <string.h>

#include <text/text.h>

#include "ui/core.h"

static const uint8_t colors[FW89_C_COUNT] = {
        [FW89_C_TEXT] = UI_C_TEXT,
        [FW89_C_TEXT2] = UI_C_TEXT2,
        [FW89_C_TEXT3] = UI_C_TEXT3,
        [FW89_C_ACCENT] = UI_C_ACCENT,
        [FW89_C_ON_ACCENT] = UI_C_ON_ACCENT,
        [FW89_C_OK] = UI_C_OK,
        [FW89_C_WARN] = UI_C_WARN,
        [FW89_C_DANGER] = UI_C_DANGER,
        [FW89_C_BG] = UI_C_BG,
        [FW89_C_SURFACE] = UI_C_SURFACE,
        [FW89_C_RAISED] = UI_C_RAISED,
        [FW89_C_LINE] = UI_C_LINE,
};

static const int32_t gaps[] = {0, UI_SPACE_XS, UI_SPACE_S, UI_SPACE_M, UI_SPACE_L, UI_SPACE_XL};

static const uint8_t types[] = {
        [FW89_TEXT_CAPTION] = UI_T_CAPTION,
        [FW89_TEXT_CAPTION_STRONG] = UI_T_CAPTION_STRONG,
        [FW89_TEXT_BODY] = UI_T_BODY,
        [FW89_TEXT_BODY_STRONG] = UI_T_BODY_STRONG,
        [FW89_TEXT_TITLE] = UI_T_TITLE,
        [FW89_TEXT_HEADLINE] = UI_T_HEADLINE,
        [FW89_TEXT_CLOCK] = UI_T_DISPLAY,
        [FW89_TEXT_MONO] = UI_T_MONO,
};

static const uint8_t icon_sizes[] = {
        [FW89_ICONSIZE_SMALL] = UI_IS_STATUS,
        [FW89_ICONSIZE_INLINE] = UI_IS_INLINE,
        [FW89_ICONSIZE_LIST] = UI_IS_LIST,
        [FW89_ICONSIZE_MENU] = UI_IS_MENU,
        [FW89_ICONSIZE_HERO] = UI_IS_HERO,
};

#define N(a) (sizeof(a) / sizeof((a)[0]))

enum ui_color ui_sdk_color(int c) {
	return c >= 0 && c < FW89_C_COUNT ? (enum ui_color)colors[c] : UI_C_TEXT;
}

static int32_t gap_px(int gap) {
	return gap >= 0 && (size_t)gap < N(gaps) ? gaps[gap] : 0;
}

static enum ui_type type_of(int style) {
	return (enum ui_type)types[style >= 0 && (size_t)style < N(types) ? style : FW89_TEXT_BODY];
}

int fw89_text_width(int style, const char *text, size_t len) {
	const lv_font_t *font = ui_font(type_of(style));
	const uint8_t *p = (const uint8_t *)text;
	size_t i = 0, k;
	int w = 0;
	if (!text || !len)
		return 0;
	/* As a label draws it: each glyph's advance with its kerning against the next one. */
	uint32_t letter = tx_utf8_decode(p, len, &k);
	for (i = k; letter; i += k) {
		uint32_t next = i < len ? tx_utf8_decode(p + i, len - i, &k) : 0;
		w += lv_font_get_glyph_width(font, letter, next);
		letter = next;
	}
	return w;
}

int fw89_text_line(int style) {
	return (int)ui_line(type_of(style));
}

void fw89_panel_area(fw89_screen *s, int *w, int *h) {
	bool pad = !s->full && !s->nopad;
	if (w)
		*w = (int)(UI_SCREEN_W - (pad ? 2 * UI_PAD : 0));
	if (h)
		*h = (int)(ui_body_height(s) - (pad ? UI_SPACE_S + UI_SPACE_M : 0));
}

/* --- Records ------------------------------------------------------------------------------- */

void ui_panel_free(fw89_screen *s) {
	for (unsigned i = 0; i < s->panel.n; i++)
		lv_free(s->panel.els[i].text);
	lv_free(s->panel.els);
	memset(&s->panel, 0, sizeof(s->panel));
}

void ui_panel_unbuilt(fw89_screen *s) {
	for (unsigned i = 0; i < s->panel.n; i++)
		s->panel.els[i].obj = s->panel.els[i].fill = NULL;
}

static struct ui_el *el_get(fw89_screen *s, fw89_el el) {
	return s->body == UI_BODY_PANEL && el >= 0 && (unsigned)el < s->panel.n ? &s->panel.els[el]
	                                                                        : NULL;
}

/* Adds an element under parent (a box); -1 if parent isn't one. */
static fw89_el add(fw89_screen *s, fw89_el parent, uint8_t kind, unsigned flags) {
	struct ui_panel *p = &s->panel;
	struct ui_el *pe = el_get(s, parent);
	if (s->body != UI_BODY_PANEL || (p->n && (!pe || pe->kind != UI_EL_BOX)))
		return -1;
	if (p->n == p->cap) {
		unsigned cap = p->cap ? p->cap * 2 : 16;
		struct ui_el *els = lv_realloc(p->els, cap * sizeof(*els));
		LV_ASSERT_MALLOC(els);
		p->els = els;
		p->cap = cap;
	}
	struct ui_el *e = &p->els[p->n];
	memset(e, 0, sizeof(*e));
	e->kind = kind;
	e->flags = (uint16_t)flags;
	e->parent = (int16_t)parent;
	return (fw89_el)p->n++;
}

fw89_el fw89_panel(fw89_screen *s, int gap) {
	ui_panel_free(s);
	s->body = UI_BODY_PANEL;
	fw89_el root = add(s, FW89_EL_ROOT, UI_EL_BOX, 0);
	s->panel.els[root].gap = (uint8_t)gap;
	return root;
}

fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap) {
	fw89_el el = add(s, parent, UI_EL_BOX, flags);
	if (el >= 0)
		s->panel.els[el].gap = (uint8_t)gap;
	return el;
}

fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text) {
	fw89_el el = add(s, parent, UI_EL_TEXT, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->style = (uint8_t)(style >= 0 && (size_t)style < N(types) ? style : FW89_TEXT_BODY);
		e->color = (uint8_t)color;
		e->text = ui_strdup(text ? text : "");
	}
	return el;
}

fw89_el fw89_el_icon(
        fw89_screen *s, fw89_el parent, unsigned flags, uint16_t icon, int size, int color) {
	fw89_el el = add(s, parent, UI_EL_ICON, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->icon = icon;
		e->size =
		        (uint8_t)(size >= 0 && (size_t)size < N(icon_sizes) ? size : FW89_ICONSIZE_INLINE);
		e->color = (uint8_t)color;
	}
	return el;
}

fw89_el fw89_el_image(fw89_screen *s, fw89_el parent, unsigned flags, const uint16_t *px, int w,
        int h, int stride) {
	fw89_el el = add(s, parent, UI_EL_IMAGE, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->px = px;
		e->w = (int16_t)w;
		e->h = (int16_t)h;
		e->stride = (int16_t)(stride > 0 ? stride : w);
	}
	return el;
}

fw89_el fw89_el_bar(
        fw89_screen *s, fw89_el parent, unsigned flags, int width, unsigned value, unsigned max) {
	fw89_el el = add(s, parent, UI_EL_BAR, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->width = (int16_t)width;
		e->value = value;
		e->max = max;
	}
	return el;
}

/* --- Objects -------------------------------------------------------------------------------- */

static int32_t bar_pct(const struct ui_el *e) {
	if (!e->max)
		return 0;
	return (int32_t)((e->value > e->max ? e->max : e->value) * 100u / e->max);
}

static void make_box(fw89_screen *s, struct ui_el *e, lv_obj_t *parent, bool root) {
	bool row = e->flags & FW89_EL_ROW;
	lv_obj_t *o = row ? ui_row(parent, gap_px(e->gap)) : ui_col(parent, gap_px(e->gap));
	lv_flex_align_t main = LV_FLEX_ALIGN_START,
	                cross = row ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START;
	if (e->flags & FW89_EL_CENTER) {
		cross = LV_FLEX_ALIGN_CENTER;
		if (row)
			main = LV_FLEX_ALIGN_CENTER;
	} else if (e->flags & FW89_EL_END) {
		cross = LV_FLEX_ALIGN_END;
	}
	lv_obj_set_flex_align(o, main, cross, cross);
	if (e->flags & FW89_EL_CARD) {
		ui_set_bg(o, UI_C_SURFACE, s->wall ? 224 : LV_OPA_COVER);
		lv_obj_set_style_radius(o, UI_RADIUS_L, 0);
		lv_obj_set_style_pad_all(o, UI_SPACE_M, 0);
	}
	if (root) {
		lv_obj_set_size(o, UI_SCREEN_W, LV_PCT(100));
		/* A full-screen body (a MIDlet's pixels) has no padding: its image is the screen; nor has
		   a NO_PAD one (a picture between the bars). */
		if (!s->full && !s->nopad) {
			lv_obj_set_style_pad_top(o, UI_SPACE_S, 0);
			lv_obj_set_style_pad_bottom(o, UI_SPACE_M, 0);
			lv_obj_set_style_pad_hor(o, UI_PAD, 0);
		}
	}
	e->obj = o;
}

/* sized: the text's box has a width of its own. A box in a row that doesn't grow is as wide as
   what it holds, and a percentage of that would make the text as narrow as nothing (the field
   editors' columns of caret, value and caret). */
static void make_text(struct ui_el *e, lv_obj_t *parent, bool sized) {
	lv_obj_t *l = ui_label(parent, (enum ui_type)types[e->style], ui_sdk_color(e->color), e->text);
	if (sized)
		lv_obj_set_style_max_width(l, LV_PCT(100), 0);
	if (e->flags & (FW89_EL_CENTER | FW89_EL_END | FW89_EL_WRAP)) {
		lv_obj_set_width(l, LV_PCT(100));
		lv_obj_set_style_text_align(l,
		        e->flags & FW89_EL_CENTER ? LV_TEXT_ALIGN_CENTER
		        : e->flags & FW89_EL_END  ? LV_TEXT_ALIGN_RIGHT
		                                  : LV_TEXT_ALIGN_LEFT,
		        0);
	}
	e->obj = l;
}

static void make_image(struct ui_el *e, lv_obj_t *parent) {
	if (!e->px) {
		/* The cover placeholder: a neutral square with a note (doc/ui/README.md, "Covers"). */
		lv_obj_t *b = ui_box(parent);
		lv_obj_set_size(b, e->w, e->h);
		ui_set_bg(b, UI_C_RAISED, LV_OPA_COVER);
		lv_obj_set_style_radius(b, UI_RADIUS_M, 0);
		enum ui_icon_size is =
		        e->w >= ui_icon_px(UI_IS_HERO) + 2 * UI_SPACE_M ? UI_IS_HERO : UI_IS_LIST;
		lv_obj_center(ui_icon(b, FW89_ICON_MUSIC_NOTES | FW89_ICON_FILL, is, UI_C_TEXT3));
		e->obj = b;
		return;
	}
	memset(&e->dsc, 0, sizeof(e->dsc));
	e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	e->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	e->dsc.header.w = (uint32_t)e->w;
	e->dsc.header.h = (uint32_t)e->h;
	e->dsc.header.stride = (uint32_t)e->stride * 2;
	e->dsc.data_size = (uint32_t)e->stride * 2 * (uint32_t)e->h;
	e->dsc.data = (const uint8_t *)e->px;
	lv_obj_t *img = lv_image_create(parent);
	lv_image_set_src(img, &e->dsc);
	e->obj = img;
}

static void make_bar(struct ui_el *e, lv_obj_t *parent) {
	lv_obj_t *track = ui_box(parent);
	lv_obj_set_size(track, e->width > 0 ? e->width : LV_PCT(100), UI_PROGRESS);
	lv_obj_set_style_radius(track, 2, 0);
	ui_set_bg(track, UI_C_LINE, LV_OPA_COVER);
	lv_obj_t *fill = ui_box(track);
	lv_obj_set_size(fill, LV_PCT(bar_pct(e)), UI_PROGRESS);
	lv_obj_set_style_radius(fill, 2, 0);
	ui_set_bg(fill, UI_C_ACCENT, LV_OPA_COVER);
	e->obj = track;
	e->fill = fill;
}

void ui_panel_build(fw89_screen *s) {
	struct ui_panel *p = &s->panel;
	for (unsigned i = 0; i < p->n; i++) {
		struct ui_el *e = &p->els[i];
		lv_obj_t *parent = i ? p->els[e->parent].obj : s->bodyobj;
		bool in_row = i && (p->els[e->parent].flags & FW89_EL_ROW);
		switch (e->kind) {
			case UI_EL_BOX:
				make_box(s, e, parent, i == 0);
				break;
			case UI_EL_TEXT: {
				const struct ui_el *box = &p->els[e->parent];
				bool box_in_row = e->parent && (p->els[box->parent].flags & FW89_EL_ROW);
				make_text(e, parent, !box_in_row || (box->flags & FW89_EL_GROW));
				break;
			}
			case UI_EL_ICON:
				e->obj = ui_icon(parent, e->icon, (enum ui_icon_size)icon_sizes[e->size],
				        ui_sdk_color(e->color));
				break;
			case UI_EL_IMAGE:
				make_image(e, parent);
				break;
			case UI_EL_BAR:
				make_bar(e, parent);
				break;
			default:
				break;
		}
		if (!i)
			continue;
		if (e->flags & FW89_EL_FILL) {
			if (in_row)
				lv_obj_set_height(e->obj, LV_PCT(100));
			else
				lv_obj_set_width(e->obj, LV_PCT(100));
		}
		if (e->flags & FW89_EL_GROW)
			lv_obj_set_flex_grow(e->obj, 1);
		if (e->flags & FW89_EL_HIDDEN)
			lv_obj_set_hidden(e->obj, true);
	}
	/* Data text scrolls only if it doesn't fit, which is known once laid out. */
	for (unsigned i = 0; i < p->n; i++)
		if (p->els[i].kind == UI_EL_TEXT && (p->els[i].flags & FW89_EL_DATA))
			ui_label_data(p->els[i].obj, true);
}

/* --- Changes -------------------------------------------------------------------------------- */

void fw89_el_set_text(fw89_screen *s, fw89_el el, const char *text) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_TEXT || !strcmp(e->text, text ? text : ""))
		return;
	ui_strset(&e->text, text ? text : "");
	if (e->obj) {
		lv_label_set_text(e->obj, e->text);
		if (e->flags & FW89_EL_DATA)
			ui_label_data(e->obj, true);
		ui_changed();
	}
}

void fw89_el_set_color(fw89_screen *s, fw89_el el, int color) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->color == color)
		return;
	e->color = (uint8_t)color;
	if (!e->obj)
		return;
	if (e->kind == UI_EL_TEXT || e->kind == UI_EL_ICON)
		lv_obj_set_style_text_color(e->obj, ui_color(ui_sdk_color(color)), 0);
	else if (e->kind == UI_EL_BAR)
		ui_set_bg(e->fill, ui_sdk_color(color), LV_OPA_COVER);
	ui_changed();
}

void fw89_el_set_icon(fw89_screen *s, fw89_el el, uint16_t icon) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_ICON || e->icon == icon)
		return;
	e->icon = icon;
	if (e->obj) {
		ui_icon_set(e->obj, icon);
		ui_changed();
	}
}

void fw89_el_set_value(fw89_screen *s, fw89_el el, unsigned value) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_BAR || e->value == value)
		return;
	e->value = value;
	if (e->fill) {
		lv_obj_set_width(e->fill, LV_PCT(bar_pct(e)));
		ui_changed();
	}
}

void fw89_el_set_hidden(fw89_screen *s, fw89_el el, bool hidden) {
	struct ui_el *e = el_get(s, el);
	if (!e || !el || !!(e->flags & FW89_EL_HIDDEN) == hidden)
		return;
	e->flags = (uint16_t)(hidden ? e->flags | FW89_EL_HIDDEN : e->flags & ~FW89_EL_HIDDEN);
	if (e->obj) {
		lv_obj_set_hidden(e->obj, hidden);
		ui_changed();
	}
}

void fw89_el_refresh(fw89_screen *s, fw89_el el) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_IMAGE || !e->obj || !e->px)
		return;
	/* No image cache (lv_conf.h LV_CACHE_DEF_SIZE 0): the pixels are read on every draw. */
	lv_obj_invalidate(e->obj);
	ui_changed();
}
