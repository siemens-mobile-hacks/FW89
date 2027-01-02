/* SPDX-License-Identifier: MIT */
/*
 * Panels (fw89/ui.h): a free layout of boxes, text, icons, images and bars. build() records the
 * elements (fw89_el_*); ui_panel_build() makes their objects in one pass, since a parent is always
 * recorded before its elements. The setters change the record and, while the screen is in front,
 * the object.
 */
#include <fw89/launchable.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <text/text.h>

#include <platform/gfxstats.h>

#include "ui/core.h"
#include "ui/port.h"

#include "sdk_port.h"

static const uint8_t colors[FW89_COLOR_COUNT] = {
        [FW89_COLOR_TEXT] = UI_C_TEXT,
        [FW89_COLOR_TEXT_SECONDARY] = UI_C_TEXT2,
        [FW89_COLOR_TEXT_HINT] = UI_C_TEXT3,
        [FW89_COLOR_ACCENT] = UI_C_ACCENT_SECONDARY,
        [FW89_COLOR_TEXT_ON_ACCENT] = UI_C_ON_ACCENT,
        [FW89_COLOR_SUCCESS] = UI_C_OK,
        [FW89_COLOR_WARNING] = UI_C_WARN,
        [FW89_COLOR_DANGER] = UI_C_DANGER,
        [FW89_COLOR_BACKGROUND] = UI_C_BG,
        [FW89_COLOR_SURFACE] = UI_C_SURFACE,
        [FW89_COLOR_RAISED_SURFACE] = UI_C_RAISED,
        [FW89_COLOR_DIVIDER] = UI_C_LINE,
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
        [FW89_TEXT_MONOSPACE] = UI_T_MONO,
};

static const uint8_t icon_sizes[] = {
        [FW89_ICON_SIZE_SMALL] = UI_IS_STATUS,
        [FW89_ICON_SIZE_INLINE] = UI_IS_INLINE,
        [FW89_ICON_SIZE_LIST] = UI_IS_LIST,
        [FW89_ICON_SIZE_MENU] = UI_IS_MENU,
        [FW89_ICON_SIZE_LARGE] = UI_IS_HERO,
};

#define N(a) (sizeof(a) / sizeof((a)[0]))

/* Text on it stays readable over white. */
#define GLASS_OPA 176

enum ui_color ui_sdk_color(int c) {
	return c >= 0 && c < FW89_COLOR_COUNT ? (enum ui_color)colors[c] : UI_C_TEXT;
}

static int32_t gap_px(int gap) {
	return gap >= 0 && (size_t)gap < N(gaps) ? gaps[gap] : 0;
}

static enum ui_type type_of(int style) {
	return (enum ui_type)types[(size_t)style < N(types) ? style : FW89_TEXT_BODY];
}

bool fw89_text_get_glyph(enum fw89_text_style style, uint32_t codepoint, struct fw89_glyph *out) {
	if (!out || (unsigned)style > FW89_TEXT_BODY_STRONG ||
	        codepoint < 32 || codepoint > 0x10ffff)
		return false;
	/* Only the immutable face. The UI can unpin a fallback during a worker's draw.
	   Tabs have a synthetic double width and no corresponding bitmap. */
	const lv_font_t *font = ui_builtin_font(type_of(style));
	const lv_font_fmt_txt_dsc_t *face = font->dsc;
	lv_font_glyph_dsc_t d;
	if ((face->bpp != 1 && face->bpp != 4) || face->bitmap_format || face->stride ||
	        !font->get_glyph_dsc(font, &d, codepoint, 0))
		return false;
	*out = (struct fw89_glyph){
	        .pixels = face->glyph_bitmap + face->glyph_dsc[d.gid.index].bitmap_index,
	        .x = d.ofs_x,
	        .y = -d.ofs_y - (int)d.box_h,
	        .width = d.box_w,
	        .height = d.box_h,
	        .advance = d.adv_w,
	        .ascent = font->line_height - font->base_line,
	        .line_height = font->line_height,
	        .bits_per_pixel = face->bpp,
	};
	return true;
}

int fw89_text_part_width(enum fw89_text_style style, const char *text, size_t len) {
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

int fw89_theme_gap(enum fw89_gap gap) {
	return (int)gap_px(gap);
}

int fw89_text_line_height(enum fw89_text_style style) {
	return (int)ui_line(type_of(style));
}

int fw89_text_count_wrapped_lines(enum fw89_text_style style, const char *text, int width, int *widest) {
	const lv_font_t *font = ui_font(type_of(style));
	lv_point_t size = {0, 0};
	if (text && *text)
		lv_text_get_size(&size, text, font, 0, 0, width, LV_TEXT_FLAG_NONE);
	if (widest)
		*widest = (int)size.x;
	return (int)(size.y / lv_font_get_line_height(font));
}

void fw89_panel_get_inner_size(fw89_screen *s, int *w, int *h) {
	bool pad = !s->full && !s->nopad;
	if (w)
		*w = (int)(UI_SCREEN_W - (pad ? 2 * UI_PAD : 0));
	if (h)
		*h = (int)(ui_body_height(s) - (pad ? UI_SPACE_S + UI_SPACE_M : 0));
}

/* The lines of a FW89_ELEMENT_WRAP text (its record's max) without fw89_element_set_max_lines. */
#define WRAP_LINES 3

/* --- Records ------------------------------------------------------------------------------- */

static void frame_unheld(void);

void ui_panel_free(fw89_screen *s) {
	for (unsigned i = 0; i < s->panel.n; i++) {
		lv_free(s->panel.els[i].text);
		if (s->panel.els[i].src) {
			frame_unheld();
			s->panel.els[i].src->close();
		}
	}
	lv_free(s->panel.els);
	memset(&s->panel, 0, sizeof(s->panel));
}

void ui_panel_unbuilt(fw89_screen *s) {
	for (unsigned i = 0; i < s->panel.n; i++)
		s->panel.els[i].obj = s->panel.els[i].fill = NULL;
}

static struct ui_el *el_get(fw89_screen *s, fw89_element el) {
	return s->body == UI_BODY_PANEL && el >= 0 && (unsigned)el < s->panel.n ? &s->panel.els[el]
	                                                                        : NULL;
}

/* Adds an element under parent (a box); -1 if parent isn't one. */
static fw89_element add(fw89_screen *s, fw89_element parent, uint8_t kind, unsigned flags) {
	struct ui_panel *p = &s->panel;
	struct ui_el *pe = el_get(s, parent);
	if (s->body != UI_BODY_PANEL || p->n >= INT16_MAX || (!p->n && parent != 0) ||
	        (p->n && (!pe || pe->kind != UI_EL_BOX)))
		return -1;
	if (p->n == p->cap) {
		unsigned cap = p->cap ? p->cap * 2 : 16;
		struct ui_el *els = lv_realloc(p->els, cap * sizeof(*els));
		if (!els)
			return FW89_ELEMENT_INVALID;
		p->els = els;
		p->cap = cap;
	}
	struct ui_el *e = &p->els[p->n];
	memset(e, 0, sizeof(*e));
	e->kind = kind;
	e->flags = (uint16_t)flags;
	e->parent = (int16_t)parent;
	return (fw89_element)p->n++;
}

fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	ui_panel_free(s);
	s->body = UI_BODY_PANEL;
	fw89_element root = add(s, FW89_ELEMENT_ROOT, UI_EL_BOX, 0);
	if (root == FW89_ELEMENT_INVALID) {
		s->body = UI_BODY_NONE;
		return root;
	}
	s->panel.els[root].gap = (uint8_t)gap;
	return root;
}

fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	fw89_element el = add(s, parent, UI_EL_BOX, flags);
	if (el >= 0)
		s->panel.els[el].gap = (uint8_t)gap;
	return el;
}

fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	fw89_element el = add(s, parent, UI_EL_TEXT, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->style = (uint8_t)((size_t)style < N(types) ? style : FW89_TEXT_BODY);
		e->color = (uint8_t)color;
		e->text = ui_strdup(text ? text : "");
		e->max = WRAP_LINES;
	}
	return el;
}

fw89_element fw89_panel_add_icon(
        fw89_screen *s, fw89_element parent, uint32_t flags, uint16_t icon, enum fw89_icon_size size, enum fw89_color color) {
	fw89_element el = add(s, parent, UI_EL_ICON, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->icon = icon;
		e->size =
		        (uint8_t)((size_t)size < N(icon_sizes) ? size : FW89_ICON_SIZE_INLINE);
		e->color = (uint8_t)color;
	}
	return el;
}

fw89_element fw89_panel_add_image(fw89_screen *s, fw89_element parent, uint32_t flags, const uint16_t *px, int w,
        int h, int stride) {
	fw89_element el = add(s, parent, UI_EL_IMAGE, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->px = px;
		e->w = (int16_t)w;
		e->h = (int16_t)h;
		e->stride = (int16_t)(stride > 0 ? stride : w);
	}
	return el;
}

fw89_element fw89_panel_add_progress_bar(
        fw89_screen *s, fw89_element parent, uint32_t flags, int width, unsigned value, unsigned max) {
	fw89_element el = add(s, parent, UI_EL_BAR, flags);
	if (el >= 0) {
		struct ui_el *e = &s->panel.els[el];
		e->width = (int16_t)width;
		e->value = value;
		e->max = max;
	}
	return el;
}

void fw89_element_place_at(fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	struct ui_el *e = el_get(s, el);
	if (!e || !el)
		return;
	e->placed = true;
	e->place = (lv_area_t){x, y, w, h};
}

/* --- Objects -------------------------------------------------------------------------------- */

static int32_t bar_pct(const struct ui_el *e) {
	if (!e->max)
		return 0;
	return (int32_t)((e->value > e->max ? e->max : e->value) * 100u / e->max);
}

static void make_box(fw89_screen *s, struct ui_el *e, lv_obj_t *parent, bool root) {
	bool row = e->flags & FW89_ELEMENT_ROW;
	lv_obj_t *o = row ? ui_row(parent, gap_px(e->gap)) : ui_col(parent, gap_px(e->gap));
	lv_flex_align_t main = LV_FLEX_ALIGN_START,
	                cross = row ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START;
	if (e->flags & FW89_ELEMENT_ALIGN_CENTER) {
		cross = LV_FLEX_ALIGN_CENTER;
		if (row)
			main = LV_FLEX_ALIGN_CENTER;
	} else if (e->flags & FW89_ELEMENT_ALIGN_END) {
		cross = LV_FLEX_ALIGN_END;
	}
	lv_obj_set_flex_align(o, main, cross, cross);
	if (e->flags & FW89_ELEMENT_INPUT_FIELD) {
		ui_set_bg(o, UI_C_INPUT_BACKGROUND, LV_OPA_COVER);
		lv_obj_set_style_border_color(o, ui_color(UI_C_INPUT_FOCUS_BORDER), 0);
		lv_obj_set_style_border_width(o, 1, 0);
		lv_obj_set_style_radius(o, UI_RADIUS_S, 0);
		lv_obj_set_style_pad_all(o, UI_SPACE_S, 0);
	} else if (e->flags & FW89_ELEMENT_CARD) {
		ui_set_bg(o, e->flags & FW89_ELEMENT_SELECTED ? UI_C_ACCENT : UI_C_SURFACE,
		        s->wall ? 224 : LV_OPA_COVER);
		lv_obj_set_style_radius(o, UI_RADIUS_L, 0);
		lv_obj_set_style_pad_all(o, UI_SPACE_M, 0);
	}
	if (e->flags & FW89_ELEMENT_SEE_THROUGH)
		ui_set_bg(o, UI_C_BG, GLASS_OPA);
	if (e->flags & FW89_ELEMENT_COMPACT) {
		/* Centred text keeps clear of a card's sides by itself. */
		bool sides = (e->flags & FW89_ELEMENT_CARD) && !(e->flags & FW89_ELEMENT_ALIGN_CENTER);
		lv_obj_set_style_pad_hor(o, sides ? UI_SPACE_S : 0, 0);
		lv_obj_set_style_pad_ver(o, 1, 0);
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

/* Compact text doubles as a selectable tile without a flex box per cell. */
static void tile(lv_obj_t *l, int color) {
	if (color == FW89_COLOR_TEXT_ON_ACCENT) {
		ui_set_bg(l, UI_C_ACCENT, LV_OPA_COVER);
		lv_obj_set_style_radius(l, UI_RADIUS_L, 0);
	} else {
		lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
	}
}

/* sized: the text's box has a width of its own. A box in a row that doesn't grow is as wide as
   what it holds, and a percentage of that would make the text as narrow as nothing (the field
   editors' columns of caret, value and caret). */
static void make_text(struct ui_el *e, lv_obj_t *parent, bool sized) {
	lv_obj_t *l = ui_label(parent, (enum ui_type)types[e->style], ui_sdk_color(e->color), e->text);
	if (sized)
		lv_obj_set_style_max_width(l, LV_PCT(100), 0);
	if (e->flags & (FW89_ELEMENT_ALIGN_CENTER | FW89_ELEMENT_ALIGN_END | FW89_ELEMENT_WRAP)) {
		lv_obj_set_width(l, LV_PCT(100));
		lv_obj_set_style_text_align(l,
		        e->flags & FW89_ELEMENT_ALIGN_CENTER ? LV_TEXT_ALIGN_CENTER
		        : e->flags & FW89_ELEMENT_ALIGN_END  ? LV_TEXT_ALIGN_RIGHT
		                                  : LV_TEXT_ALIGN_LEFT,
		        0);
	}
	if (e->flags & FW89_ELEMENT_COMPACT) {
		int pad = UI_SQUARE ? 0 : 1;
		lv_obj_set_style_pad_ver(l, pad, 0);
		lv_obj_set_height(l, ui_line((enum ui_type)types[e->style]) + 2 * pad);
		if (e->color == FW89_COLOR_TEXT_ON_ACCENT)
			tile(l, e->color);
	}
	e->obj = l;
}

/*
 * A frame's pixels stay still from the first time a refresh draws its image to the refresh's
 * end (D88): the writer waits meanwhile, so the refresh shows one frame whole, under whatever
 * LVGL draws over it. A snapshot (the switcher's) draws outside a refresh: the UI thread's loop
 * ends the hold after it (ui_panel_frame_unhold).
 */
static const struct sdk_frame_src *held;

static void frame_unheld(void) {
	if (held) {
		held->release();
		held = NULL;
	}
}

void ui_panel_frame_unhold(void) {
	frame_unheld();
}

static void frame_refr_ready(lv_event_t *ev) {
	(void)ev;
	frame_unheld();
}

static void frame_draw(lv_event_t *ev) {
	const struct sdk_frame_src *src = lv_event_get_user_data(ev);
	if (held == src)
		return;
	frame_unheld();
	static lv_display_t *registered;
	lv_display_t *d = lv_obj_get_display(lv_event_get_target_obj(ev));
	if (d != registered) {
		lv_display_add_event_cb(d, frame_refr_ready, LV_EVENT_REFR_READY, NULL);
		registered = d;
	}
	src->hold();
	held = src;
}

static void make_frame(struct ui_el *e, lv_obj_t *parent) {
	memset(&e->dsc, 0, sizeof(e->dsc));
	e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	e->dsc.header.cf = LV_COLOR_FORMAT_XRGB8888;
	e->dsc.header.w = (uint32_t)e->w;
	e->dsc.header.h = (uint32_t)e->h;
	e->dsc.header.stride = (uint32_t)e->stride * 4;
	e->dsc.data_size = (uint32_t)e->stride * 4 * (uint32_t)e->h;
	e->dsc.data = (const uint8_t *)e->px32;
	lv_obj_t *img = lv_image_create(parent);
	lv_image_set_src(img, &e->dsc);
	lv_obj_add_event_cb(img, frame_draw, LV_EVENT_DRAW_MAIN_BEGIN, (void *)e->src);
	e->obj = img;
}

static void make_image(struct ui_el *e, lv_obj_t *parent) {
	if (e->src) {
		make_frame(e, parent);
		return;
	}
	if (!e->px) {
		/* The cover placeholder: a neutral square with a note (doc/ui/README.md, "Covers"). */
		lv_obj_t *b = ui_box(parent);
		lv_obj_set_size(b, e->w, e->h);
		ui_set_bg(b, UI_C_MEDIA_ALBUM_PLACEHOLDER, LV_OPA_COVER);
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
	ui_set_bg(track, UI_C_PROGRESS_TRACK, LV_OPA_COVER);
	lv_obj_t *fill = ui_box(track);
	lv_obj_set_size(fill, LV_PCT(bar_pct(e)), UI_PROGRESS);
	lv_obj_set_style_radius(fill, 2, 0);
	ui_set_bg(fill, UI_C_PROGRESS_FILL, LV_OPA_COVER);
	e->obj = track;
	e->fill = fill;
}

void ui_panel_build(fw89_screen *s) {
	struct ui_panel *p = &s->panel;
	for (unsigned i = 0; i < p->n; i++) {
		struct ui_el *e = &p->els[i];
		lv_obj_t *parent = i ? p->els[e->parent].obj : s->bodyobj;
		bool in_row = i && (p->els[e->parent].flags & FW89_ELEMENT_ROW);
		switch (e->kind) {
			case UI_EL_BOX:
				make_box(s, e, parent, i == 0);
				break;
			case UI_EL_TEXT: {
				const struct ui_el *box = &p->els[e->parent];
				bool box_in_row = e->parent && (p->els[box->parent].flags & FW89_ELEMENT_ROW);
				make_text(e, parent, !box_in_row || (box->flags & FW89_ELEMENT_GROW));
				break;
			}
			case UI_EL_ICON:
				if (e->text)
					e->obj = ui_app_icon(parent, e->text, ui_icon_px(icon_sizes[e->size]),
					        ui_sdk_color(e->color));
				if (!e->obj && e->text)
					e->obj = ui_icon_own(parent, e->icon, (enum ui_icon_size)icon_sizes[e->size],
					        ui_sdk_color(e->color));
				else if (!e->obj)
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
		if (e->kind == UI_EL_BOX && e->width > 0)
			lv_obj_set_width(e->obj, e->width);
		if (e->flags & FW89_ELEMENT_FILL) {
			if (in_row)
				lv_obj_set_height(e->obj, LV_PCT(100));
			else
				lv_obj_set_width(e->obj, LV_PCT(100));
		}
		if (e->flags & FW89_ELEMENT_GROW)
			lv_obj_set_flex_grow(e->obj, 1);
		if (e->flags & FW89_ELEMENT_HIDDEN)
			lv_obj_set_hidden(e->obj, true);
		if (e->placed) {
			lv_obj_set_ignore_layout(e->obj, true);
			lv_obj_set_pos(e->obj, e->place.x1, e->place.y1);
			if (e->place.x2 > 0)
				lv_obj_set_width(e->obj, e->place.x2);
			if (e->place.y2 > 0)
				lv_obj_set_height(e->obj, e->place.y2);
		}
	}
	/* Data text scrolls only if it doesn't fit, which is known once laid out. */
	for (unsigned i = 0; i < p->n; i++) {
		struct ui_el *e = &p->els[i];
		if (e->kind != UI_EL_TEXT)
			continue;
		if (e->flags & FW89_ELEMENT_WRAP)
			ui_label_wrap(e->obj, (int)e->max);
		else if (e->flags & FW89_ELEMENT_SCROLLS)
			ui_label_data(e->obj, true);
	}
}

/* --- Changes -------------------------------------------------------------------------------- */

void fw89_element_set_width(fw89_screen *s, fw89_element el, int width) {
	struct ui_el *e = el_get(s, el);
	if (!e || !el || e->kind != UI_EL_BOX || e->width == width)
		return;
	e->width = (int16_t)width;
	if (e->obj) {
		lv_obj_set_width(e->obj, width > 0 ? width : LV_SIZE_CONTENT);
		ui_changed();
	}
}

void fw89_element_set_max_lines(fw89_screen *s, fw89_element el, unsigned lines) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_TEXT || e->max == lines)
		return;
	e->max = lines;
	if (e->obj && (e->flags & FW89_ELEMENT_WRAP)) {
		ui_label_wrap(e->obj, (int)lines);
		ui_changed();
	}
}

void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_TEXT || !strcmp(e->text, text ? text : ""))
		return;
	ui_strset(&e->text, text ? text : "");
	if (e->obj) {
		if (e->flags & FW89_ELEMENT_SCROLLS)
			ui_label_data(e->obj, false); /* the new text starts at its beginning */
		lv_label_set_text(e->obj, e->text);
		if (e->flags & FW89_ELEMENT_WRAP)
			ui_label_wrap(e->obj, (int)e->max);
		else if (e->flags & FW89_ELEMENT_SCROLLS)
			ui_label_data(e->obj, true);
		ui_changed();
	}
}

void fw89_element_set_color(fw89_screen *s, fw89_element el, enum fw89_color color) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->color == color)
		return;
	e->color = (uint8_t)color;
	if (!e->obj)
		return;
	if (e->kind == UI_EL_TEXT && (e->flags & FW89_ELEMENT_COMPACT))
		tile(e->obj, color);
	if (e->kind == UI_EL_TEXT || e->kind == UI_EL_ICON)
		lv_obj_set_style_text_color(e->obj, ui_color(ui_sdk_color(color)), 0);
	else if (e->kind == UI_EL_BAR)
		ui_set_bg(e->fill, ui_sdk_color(color), LV_OPA_COVER);
	ui_changed();
}

void fw89_element_set_icon(fw89_screen *s, fw89_element el, uint16_t icon) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_ICON || e->icon == icon)
		return;
	e->icon = icon;
	if (e->obj) {
		ui_icon_set(e->obj, icon);
		ui_changed();
	}
}

void fw89_element_set_progress(fw89_screen *s, fw89_element el, unsigned value) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_BAR || e->value == value)
		return;
	int32_t shown = bar_pct(e);
	e->value = value;
	if (e->fill && bar_pct(e) != shown) {
		lv_obj_set_width(e->fill, LV_PCT(bar_pct(e)));
		ui_changed();
	}
}

void fw89_element_set_hidden(fw89_screen *s, fw89_element el, bool hidden) {
	struct ui_el *e = el_get(s, el);
	if (!e || !el || !!(e->flags & FW89_ELEMENT_HIDDEN) == hidden)
		return;
	e->flags = (uint16_t)(hidden ? e->flags | FW89_ELEMENT_HIDDEN : e->flags & ~FW89_ELEMENT_HIDDEN);
	if (e->obj) {
		lv_obj_set_hidden(e->obj, hidden);
		ui_changed();
	}
}

#ifdef __NuttX__
static bool overlap(const lv_area_t *a, const lv_area_t *b) {
	return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

static bool inside(const lv_area_t *a, const lv_area_t *b) {
	return a->x1 >= b->x1 && a->x2 <= b->x2 && a->y1 >= b->y1 && a->y2 <= b->y2;
}

/* Whether o, or something in it, may draw over a. Leaves are taken to draw. */
static bool covers(lv_obj_t *o, const lv_area_t *a) {
	lv_area_t c;
	if (lv_obj_is_hidden(o))
		return false;
	lv_obj_get_coords(o, &c);
	if (!overlap(&c, a))
		return false;
	uint32_t n = lv_obj_get_child_count(o);
	if (!n || lv_obj_get_style_bg_opa(o, LV_PART_MAIN) != LV_OPA_TRANSP ||
	        lv_obj_get_style_border_width(o, LV_PART_MAIN))
		return true;
	for (uint32_t i = 0; i < n; i++)
		if (covers(lv_obj_get_child(o, (int32_t)i), a))
			return true;
	return false;
}

/* The display's top and system layers are empty full-screen objects: only their children draw. */
static bool layer_covers(lv_obj_t *layer, const lv_area_t *a) {
	uint32_t n = lv_obj_get_child_count(layer);
	for (uint32_t i = 0; i < n; i++)
		if (covers(lv_obj_get_child(layer, (int32_t)i), a))
			return true;
	return false;
}

/*
 * The direct path (D88 for the MIDlet's frame): the image goes from its pixels to the panel when it
 * is wholly on the screen in front, unscaled, with nothing drawn after it over the rows sent (no
 * popup, no layer, no other element) and no animation running. Otherwise LVGL draws it. The rows
 * y..y+h of the image are sent whole: they are contiguous in memory. x, y, w, h: the part of the
 * image to send.
 */
static const char *direct_fails(
        fw89_screen *s, struct ui_el *e, int x, int y, int w, int h, lv_area_t *a) {
	char path[64];
	if (ui_front() != s || s->ov != UI_OV_NONE)
		return "not in front";
	path[0] = 0;
	ui_layer_path(path, sizeof(path));
	if (path[0])
		return "layer";
	if (lv_anim_count_running())
		return "animation";
	if (lv_obj_get_screen(e->obj) != lv_screen_active())
		return "screen";
	lv_obj_get_coords(e->obj, a);
	if (lv_area_get_width(a) != e->w || lv_area_get_height(a) != e->h)
		return "scaled";
	lv_display_t *d = lv_obj_get_display(e->obj);
	if (a->x1 < 0 || a->y1 < 0 || a->x2 >= lv_display_get_horizontal_resolution(d) ||
	        a->y2 >= lv_display_get_vertical_resolution(d))
		return "off screen";
	a->x1 += x;
	a->x2 = a->x1 + w - 1;
	a->y1 += y;
	a->y2 = a->y1 + h - 1;
	for (lv_obj_t *c = e->obj, *p; (p = lv_obj_get_parent(c)); c = p) {
		lv_area_t pa;
		lv_obj_get_coords(p, &pa);
		if (!inside(a, &pa))
			return "clipped";
		uint32_t n = lv_obj_get_child_count(p);
		for (uint32_t i = (uint32_t)lv_obj_get_index(c) + 1; i < n; i++)
			if (covers(lv_obj_get_child(p, (int32_t)i), a))
				return "covered";
	}
	if (layer_covers(lv_display_get_layer_top(d), a) || layer_covers(lv_display_get_layer_sys(d), a))
		return "covered by a layer";
	return NULL;
}

/* A frame's rows y..y+h to the panel as ARGB8888, converted by the DIF's bit map, the pixels
   held still meanwhile; false (LVGL draws them) when something covers them. */
static bool frame_direct(fw89_screen *s, struct ui_el *e, int y, int h) {
	lv_area_t a;
	const char *why = GFX_PROTO(GFX_P_JAVALVGL) ? "javalvgl" : direct_fails(s, e, 0, y, e->w, h, &a);
	uint32_t t0 = GFX_NOW();
	if (!why) {
		frame_unheld();
		e->src->hold();
		if (ui_port_direct_argb(a.x1, a.y1, a.x2, a.y2, e->px32 + (size_t)y * (size_t)e->stride) < 0)
			why = "flush";
		e->src->release();
	}
#if FW89_DIAGNOSTICS
	/* Each change between the direct path and LVGL's, once, for the tests and the owner. */
	static const char *said = "";
	if (why != said)
		printf("gfx-java: %s\n", why ? why : "direct");
	said = why;
#endif
	if (why)
		return false;
	GFX_ADD(GFX_JAVA_DIRECT, t0, (uint32_t)(e->w * h));
	return true;
}
#endif

fw89_element sdk_ui_frame(fw89_screen *s, fw89_element parent, unsigned flags, const uint32_t *px, int w,
        int h, const struct sdk_frame_src *src) {
	fw89_element el = add(s, parent, UI_EL_IMAGE, flags);
	if (el < 0) {
		src->close();
		return el;
	}
	struct ui_el *e = &s->panel.els[el];
	e->px32 = px;
	e->src = src;
	e->w = (int16_t)w;
	e->h = (int16_t)h;
	e->stride = (int16_t)w;
	return el;
}

int sdk_ui_frame_refresh(fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	struct ui_el *e = el_get(s, el);
	if (!e || !e->src || x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > e->w || y + h > e->h)
		return -EINVAL;
	/* Not built (the screen is behind another): its next build draws the newest pixels. */
	if (!e->obj)
		return 0;
#ifdef __NuttX__
	if (frame_direct(s, e, y, h))
		return 1;
#endif
	lv_area_t a;
	lv_obj_get_coords(e->obj, &a);
	if (lv_area_get_width(&a) == e->w && lv_area_get_height(&a) == e->h) {
		a.x1 += x;
		a.y1 += y;
		a.x2 = a.x1 + w - 1;
		a.y2 = a.y1 + h - 1;
		lv_obj_invalidate_area(e->obj, &a);
	} else {
		/* Frame coordinates cannot be applied directly to a scaled element. */
		lv_obj_invalidate(e->obj);
	}
	ui_changed();
	return 0;
}

#if defined(__NuttX__) && FW89_DIAGNOSTICS
static bool direct(fw89_screen *s, struct ui_el *e, int y, int h) {
	static const char *said;
	if (!GFX_PROTO(GFX_P_DIRECT))
		return false;
	lv_area_t a;
	const char *why = e->stride != e->w ? "stride" : direct_fails(s, e, 0, y, e->w, h, &a);
	uint32_t t0 = GFX_NOW();
	if (!why && ui_port_direct(a.x1, a.y1, a.x2, a.y2, e->px + (size_t)y * (size_t)e->stride) < 0)
		why = "flush";
	/* Each change between the direct path and LVGL's, once, for the walks and the owner. */
	if (why != said)
		printf("gfx-direct: %s\n", why ? why : "on");
	said = why;
	if (why)
		return false;
	GFX_ADD(GFX_DIRECT, t0, (uint32_t)(e->w * h));
	return true;
}

#endif

#ifdef __NuttX__
/* The DIF takes RGB565 or converts VUY for an unobscured video rectangle. */
static int direct_video(
        fw89_screen *s, struct ui_el *e, int x, int y, int w, int h, const void *px, bool vuy,
        enum sdk_video_path path) {
	lv_area_t a;
	bool enabled = path != SDK_VIDEO_DEFAULT || gfx_proto_on(GFX_P_YUV);
	const char *why = enabled ? direct_fails(s, e, x, y, w, h, &a) : "off";
	uint32_t t0 = GFX_NOW();
	if (!why && px) {
		int r = vuy ? ui_port_direct_vuy(a.x1, a.y1, a.x2, a.y2, px)
		            : ui_port_direct(a.x1, a.y1, a.x2, a.y2, px);
		if (r < 0)
			why = "flush";
	}
#if FW89_DIAGNOSTICS
	static const char *said[2] = {"unreported", "unreported"};
	int rgb = path == SDK_VIDEO_RGB;
	if (why != said[rgb] && (why || px))
		printf("gfx-%s: %s\n", rgb ? "rgb" : "yuv", why ? why : "on");
	if (why || px)
		said[rgb] = why;
#endif
	if (why)
		return -EPERM;
	if (px)
		GFX_ADD(GFX_DIRECT, t0, (uint32_t)(w * h));
	return 0;
}
#endif

int sdk_ui_direct_video(fw89_screen *s, fw89_element el, int x, int y, int w, int h, const void *px,
        bool vuy, enum sdk_video_path path) {
	/* A previous view can still have a VUY picture queued. */
	if (vuy && path == SDK_VIDEO_RGB)
		return -EAGAIN;
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_IMAGE || !e->obj || x < 0 || y < 0 || w <= 0 || h <= 0 ||
	        x + w > e->w || y + h > e->h)
		return -EINVAL;
#ifdef __NuttX__
	return direct_video(s, e, x, y, w, h, px, vuy, path);
#else
	(void)px;
	(void)vuy;
	return -ENOTSUP;
#endif
}

void fw89_element_redraw_image_part(fw89_screen *s, fw89_element el, int x, int y, int w, int h) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_IMAGE || !e->obj || !e->px)
		return;
	if (!GFX_PROTO(GFX_P_AREA) || w <= 0 || h <= 0) {
		x = y = 0;
		w = e->w;
		h = e->h;
	}
	if (x < 0 || y < 0 || x + w > e->w || y + h > e->h)
		return;
#if defined(__NuttX__) && FW89_DIAGNOSTICS
	if (direct(s, e, y, h))
		return;
#endif
	/* No image cache (lv_conf.h LV_CACHE_DEF_SIZE 0): the pixels are read on every draw. */
	if (w == e->w && h == e->h) {
		lv_obj_invalidate(e->obj);
	} else {
		lv_area_t a;
		lv_obj_get_coords(e->obj, &a);
		a.x1 += x;
		a.y1 += y;
		a.x2 = a.x1 + w - 1;
		a.y2 = a.y1 + h - 1;
		lv_obj_invalidate_area(e->obj, &a);
	}
	ui_changed();
}

void fw89_element_redraw_image(fw89_screen *s, fw89_element el) {
	fw89_element_redraw_image_part(s, el, 0, 0, 0, 0);
}

fw89_element fw89_panel_add_launchable_icon(fw89_screen *s, fw89_element parent, uint32_t flags,
        const struct fw89_launchable_info *info, enum fw89_icon_size size, enum fw89_color color) {
	if (!info)
		return FW89_ELEMENT_INVALID;
	fw89_element el = fw89_panel_add_icon(s, parent, flags, info->icon, size, color);
	if (el >= 0 && info->app_id)
		s->panel.els[el].text = ui_strdup(info->app_id);
	return el;
}

void fw89_element_set_selected(fw89_screen *s, fw89_element el, bool selected) {
	struct ui_el *e = el_get(s, el);
	if (!e || e->kind != UI_EL_BOX || !(e->flags & FW89_ELEMENT_CARD))
		return;
	if (selected)
		e->flags |= FW89_ELEMENT_SELECTED;
	else
		e->flags &= ~FW89_ELEMENT_SELECTED;
	if (e->obj)
		ui_set_bg(e->obj, selected ? UI_C_ACCENT : UI_C_SURFACE,
		        s->wall ? 224 : LV_OPA_COVER);
}

int fw89_text_width(enum fw89_text_style style, const char *text) {
	return fw89_text_part_width(style, text, text ? strlen(text) : 0);
}
