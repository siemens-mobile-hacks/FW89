/* SPDX-License-Identifier: MIT */
/*
 * List rows (doc/ui/README.md, "Lists"; the mockups' .rw): one or two lines, menu rows with an
 * icon tile, section captions and level sliders, normal or focused (the accent bar).
 */
#include <string.h>
#include <fw89/system/market_ui.h>

#include "ui/core.h"

int32_t ui_row_height(int kind) {
	switch (kind) {
		case FW89_ROW_DOUBLE:
		case FW89_ROW_SLIDER:
			return UI_ROW_DOUBLE;
		case FW89_ROW_MENU:
			return UI_SQUARE ? UI_ROW_DOUBLE : UI_ROW_MENU;
		case FW89_ROW_SECTION:
			return UI_ROW_SECTION;
		case FW89_ROW_DENSE:
			return ui_line(UI_T_CAPTION) + 2 * UI_SPACE_XS;
		case FW89_ROW_KEY:
			return ui_line(UI_T_BODY) + 2 * ui_line(UI_T_CAPTION) + UI_SPACE_M / 2;
		default:
			return UI_ROW_SINGLE;
	}
}

int32_t ui_row_height_of(const struct fw89_row *r) {
	if (r->kind == FW89_ROW_KEY && !r->second_line)
		return UI_ROW_DOUBLE;
	if (r->kind != FW89_ROW_NOTE)
		return ui_row_height(r->kind);
	lv_point_t size;
	lv_text_get_size(&size, r->label ? r->label : "", ui_font(UI_T_CAPTION), 0, 0,
	        UI_SCREEN_W - 2 * UI_PAD, LV_TEXT_FLAG_NONE);
	return size.y + UI_SPACE_M + UI_SPACE_XS;
}

/*
 * What of a row changes with the focus, recorded while ui_row_create() makes it: a focus change
 * then recolours the row (ui_row_refocus) instead of making it again, which on SGOLD costs more
 * than drawing it.
 */
enum { PAINT_TINT, PAINT_FRAME, PAINT_BG, PAINT_DATA };
struct paint {
	lv_obj_t *o;
	uint8_t op;
	uint8_t c, c_f;      /* unfocused and focused colours */
	lv_opa_t opa, opa_f; /* TINT: opa; BG: unfocused and focused opacities */
	bool flag;           /* TINT: dim; DATA: the label follows the focus */
};
#define PAINTS 40
struct paints {
	uint8_t n;
	bool menu;
	struct paint p[];
};
static struct paint recording[PAINTS];
static unsigned nrecorded;
static bool recording_on;

static void record(struct paint p) {
	if (!recording_on)
		return;
	if (nrecorded < PAINTS)
		recording[nrecorded] = p;
	nrecorded++;
}

/* What c becomes on the focus bar. */
static enum ui_color on_focus(enum ui_color c) {
	switch (c) {
		case UI_C_MENU_ICON:
			return UI_C_MENU_SELECTION_ICON;
		case UI_C_MENU_LABEL:
			return UI_C_MENU_SELECTION_FOREGROUND;
		case UI_C_LIST_SECONDARY_FOREGROUND:
		case UI_C_TEXT_TERTIARY:
			return UI_C_LIST_SELECTION_SECONDARY_FOREGROUND;
		case UI_C_LIST_FOREGROUND:
			return UI_C_LIST_SELECTION_FOREGROUND;
		default:
			return UI_C_LIST_SELECTION_ICON;
	}
}

static void paint_tint(const struct paint *p, bool focused) {
	/* Only a plain scheme's secondary text is paler, and its dimmed rows half as strong. */
	lv_opa_t opa = focused && ui_theme_plain() ? p->opa : LV_OPA_COVER;
	if (p->flag && (focused || ui_theme_plain()))
		opa = (lv_opa_t)(opa / 2);
	ui_set_text_color(p->o, (enum ui_color)(focused ? p->c_f : p->c), opa);
}

/* Text colour of a part of the row: c normally, c_f (at opa) on the focus bar. */
static void tint_to(
        lv_obj_t *o, bool focused, enum ui_color c, enum ui_color c_f, lv_opa_t opa, bool dim) {
	if (dim && !ui_theme_plain())
		c = UI_C_LIST_DISABLED_FOREGROUND;
	struct paint p = {.o = o,
	        .op = PAINT_TINT,
	        .c = (uint8_t)c,
	        .c_f = (uint8_t)c_f,
	        .opa = opa,
	        .flag = dim};
	record(p);
	paint_tint(&p, focused);
}

static void tint(lv_obj_t *o, bool focused, enum ui_color c, lv_opa_t opa, bool dim) {
	tint_to(o, focused, c, on_focus(c), opa, dim);
}

void ui_menu_border(lv_obj_t *o, bool focused) {
	if (ui_color_argb(UI_C_MENU_SELECTION_BORDER) == ui_color_argb(UI_C_MENU_SELECTION_BACKGROUND))
		return;
	lv_obj_set_style_outline_width(o, focused ? 1 : 0, 0);
	lv_obj_set_style_outline_pad(o, -1, 0);
	lv_obj_set_style_outline_color(o, ui_color(UI_C_MENU_SELECTION_BORDER), 0);
}

static void focus_bar(lv_obj_t *row, bool menu, bool focused) {
	ui_set_bg(row, menu ? UI_C_MENU_SELECTION_BACKGROUND : UI_C_LIST_SELECTION_BACKGROUND,
	        focused ? LV_OPA_COVER : LV_OPA_TRANSP);
	if (menu)
		ui_menu_border(row, focused);
}

/* A background that differs on the focus bar. */
static void bg(lv_obj_t *o, bool focused, enum ui_color c, lv_opa_t opa, enum ui_color c_f,
        lv_opa_t opa_f) {
	record((struct paint){.o = o, .op = PAINT_BG, .c = (uint8_t)c, .c_f = (uint8_t)c_f, .opa = opa,
	        .opa_f = opa_f});
	ui_set_bg(o, focused ? c_f : c, focused ? opa_f : opa);
}

static void data(lv_obj_t *label, bool focused, bool follows) {
	record((struct paint){.o = label, .op = PAINT_DATA, .flag = follows});
	ui_label_data(label, focused && follows);
}

static void free_paints(lv_event_t *e) {
	lv_free(lv_event_get_user_data(e));
}

static void key_frame(lv_obj_t *box, bool focused) {
	enum ui_color color = focused ? UI_C_LIST_SELECTION_FOREGROUND : UI_C_LIST_SECONDARY_FOREGROUND;
	lv_obj_set_style_border_color(box, ui_color(color), 0);
	if (lv_obj_get_child_count(box) > 1)
		ui_set_bg(lv_obj_get_child(box, 1), color, LV_OPA_COVER);
}

bool ui_row_refocus(lv_obj_t *row, bool focused) {
	struct paints *ps = lv_obj_get_user_data(row);
	if (!ps)
		return false;
	focus_bar(row, ps->menu, focused);
	for (unsigned i = 0; i < ps->n; i++) {
		const struct paint *p = &ps->p[i];
		if (p->op == PAINT_TINT) {
			paint_tint(p, focused);
		} else if (p->op == PAINT_FRAME) {
			key_frame(p->o, focused);
		} else if (p->op == PAINT_BG) {
			ui_set_bg(p->o, focused ? (enum ui_color)p->c_f : (enum ui_color)p->c,
			        focused ? p->opa_f : p->opa);
		} else {
			ui_label_data(p->o, focused && p->flag);
		}
	}
	return true;
}

/* The SGOLD launcher has a fixed set of tiles. Change only the four or
 * five colors involved in focus. The ordinary rebuild path still handles
 * different row shapes, live data and rows with an action at the end. */
bool ui_menu_recolor(lv_obj_t *row, bool focused) {
	if (lv_obj_get_child_count(row) != 2)
		return false;
	lv_obj_t *tile = lv_obj_get_child(row, 0), *text = lv_obj_get_child(row, 1);
	uint32_t labels = lv_obj_get_child_count(text);
	if (lv_obj_get_child_count(tile) != 1 || !labels || labels > 2)
		return false;
	focus_bar(row, true, focused);
	ui_set_bg(tile, focused ? UI_C_MENU_SELECTION_FOREGROUND : UI_C_ACCENT_SOFT,
	        focused ? 41 : LV_OPA_COVER);
	tint(lv_obj_get_child(tile, 0), focused, UI_C_MENU_ICON, LV_OPA_COVER, false);
	tint(lv_obj_get_child(text, 0), focused, UI_C_MENU_LABEL, LV_OPA_COVER, false);
	if (labels == 2)
		tint_to(lv_obj_get_child(text, 1), focused, UI_C_LIST_SECONDARY_FOREGROUND,
		        UI_C_MENU_SELECTION_FOREGROUND, UI_OPA_SECONDARY, false);
	return true;
}

static void segments(lv_obj_t *parent, unsigned level, unsigned max, bool focused) {
	lv_obj_t *seg = ui_row(parent, UI_SEGMENT_GAP);
	lv_obj_set_width(seg, LV_PCT(100));
	lv_obj_set_style_margin_top(seg, UI_SPACE_XS, 0);
	for (unsigned i = 0; i < max; i++) {
		lv_obj_t *s = ui_box(seg);
		lv_obj_set_height(s, UI_SPACE_S + 2);
		lv_obj_set_flex_grow(s, 1);
		lv_obj_set_style_radius(s, 1, 0);
		bg(s, focused, i < level ? UI_C_SLIDER_FILL : UI_C_SLIDER_TRACK, LV_OPA_COVER,
		        UI_C_SLIDER_FOCUS_THUMB, i < level ? LV_OPA_COVER : 64);
	}
}

static void usage_bar(lv_obj_t *parent, int per_mille, bool focused) {
	lv_obj_t *ub = ui_box(parent);
	lv_obj_set_size(ub, LV_PCT(100), 2);
	lv_obj_set_style_margin_top(ub, 2, 0);
	lv_obj_set_style_radius(ub, 1, 0);
	bg(ub, focused, UI_C_SLIDER_TRACK, LV_OPA_COVER, UI_C_SLIDER_FOCUS_THUMB, 64);
	lv_obj_t *fill = ui_box(ub);
	lv_obj_set_size(fill, LV_PCT(per_mille / 10), 2);
	lv_obj_set_style_radius(fill, 1, 0);
	bg(fill, focused, UI_C_TEXT2, LV_OPA_COVER, UI_C_SLIDER_FOCUS_THUMB, LV_OPA_COVER);
}

static void free_dsc(lv_event_t *e) {
	lv_free(lv_event_get_user_data(e));
}

/* The side of a row's picture square. */
static int32_t image_side(const struct fw89_row *r) {
	return r->kind == FW89_ROW_SINGLE ? UI_COVER_ROW : UI_COVER_THUMB;
}

/* A square a picture takes, for the icon of a row without one. */
static lv_obj_t *image_box(lv_obj_t *row, const struct fw89_row *r) {
	lv_obj_t *box = ui_box(row);
	lv_obj_set_size(box, image_side(r), image_side(r));
	return box;
}

/* The row's picture on a raised square (the cover placeholder's, doc/ui/README.md "Covers"). */
static void row_image(lv_obj_t *row, const struct fw89_row *r) {
	lv_obj_t *tile = image_box(row, r);
	lv_obj_set_style_radius(tile, UI_RADIUS_S, 0);
	ui_set_bg(tile, UI_C_RAISED, LV_OPA_COVER);
	ui_rgb565(tile, r->image, r->image_width, r->image_height);
}

void ui_rgb565(lv_obj_t *tile, const uint16_t *pixels, unsigned width, unsigned height) {
	lv_image_dsc_t *dsc = lv_malloc_zeroed(sizeof(*dsc));
	LV_ASSERT_MALLOC(dsc);
	dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
	dsc->header.cf = LV_COLOR_FORMAT_RGB565;
	dsc->header.w = width;
	dsc->header.h = height;
	dsc->header.stride = (uint32_t)width * 2;
	dsc->data_size = (uint32_t)width * 2 * height;
	dsc->data = (const uint8_t *)pixels;
	lv_obj_t *img = lv_image_create(tile);
	lv_obj_add_event_cb(img, free_dsc, LV_EVENT_DELETE, dsc);
	lv_image_set_src(img, dsc);
	lv_obj_center(img);
}

/* A line of a FW89_ROW_KEY: what a press or a hold of the key does. */
static void key_line(lv_obj_t *parent, uint16_t icon, const char *text, bool f, bool dim,
        bool is_data) {
	lv_obj_t *line = ui_row(parent, UI_SPACE_XS + 1);
	lv_obj_set_width(line, LV_PCT(100));
	lv_obj_t *ic = ui_icon(line, icon, UI_IS_STATUS, UI_C_TEXT2);
	tint(ic, f, UI_C_LIST_SECONDARY_FOREGROUND, LV_OPA_COVER, false);
	lv_obj_t *l = ui_label(line, UI_T_CAPTION, UI_C_TEXT2, text);
	lv_obj_set_flex_grow(l, 1);
	tint(l, f, UI_C_LIST_SECONDARY_FOREGROUND, UI_OPA_SECONDARY, dim);
	if (is_data)
		data(l, f, true);
}

static lv_obj_t *make_row(lv_obj_t *parent, const struct fw89_row *r, bool f, bool sheet);

lv_obj_t *ui_row_create(lv_obj_t *parent, const struct fw89_row *r, bool f, bool sheet) {
	nrecorded = 0;
	recording_on = true;
	lv_obj_t *row = make_row(parent, r, f, sheet);
	recording_on = false;
	if (r->kind == FW89_ROW_SECTION || r->kind == FW89_ROW_NOTE || nrecorded > PAINTS)
		return row;
	struct paints *ps = lv_malloc(sizeof(*ps) + nrecorded * sizeof(ps->p[0]));
	if (!ps)
		return row;
	ps->n = (uint8_t)nrecorded;
	ps->menu = r->kind == FW89_ROW_MENU;
	memcpy(ps->p, recording, nrecorded * sizeof(ps->p[0]));
	lv_obj_set_user_data(row, ps);
	lv_obj_add_event_cb(row, free_paints, LV_EVENT_DELETE, ps);
	return row;
}

/* A Bluetooth address that the caption font is too wide for: nobody can tell two devices apart by the
 * start of one. */
static bool narrow_address(const struct fw89_row *r, const char *s) {
	if (UI_SCREEN_W > 132 || (r->icon == FW89_ICON_NONE && r->tail == FW89_ROW_TAIL_NONE) || !s ||
	        strlen(s) != 17)
		return false;
	for (unsigned i = 2; i < 17; i += 3)
		if (s[i] != ':')
			return false;
	return true;
}

/* "On → Off": the state now, and the one after the row is chosen. */
static void switch_state(lv_obj_t *parent, bool on, bool f) {
	lv_obj_t *group = ui_row(parent, UI_SPACE_XS / 2);
	lv_obj_set_style_pad_right(group, UI_SCREEN_W < 240 ? UI_SPACE_XS : UI_SPACE_S, 0);
	lv_obj_t *now = ui_label(
	        group, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_tr(on ? "ui.state_on" : "ui.state_off"));
	tint_to(now, f, on ? UI_C_SEMANTIC_SUCCESS : UI_C_LIST_FOREGROUND, UI_C_LIST_SELECTION_FOREGROUND,
	        LV_OPA_COVER, false);
	lv_obj_t *arrow = ui_icon(group, FW89_ICON_ARROW_RIGHT, UI_IS_STATUS, UI_C_TEXT2);
	tint(arrow, f, UI_C_LIST_SECONDARY_FOREGROUND, LV_OPA_COVER, false);
	lv_obj_t *next =
	        ui_label(group, UI_T_CAPTION, UI_C_TEXT2, ui_tr(on ? "ui.state_off" : "ui.state_on"));
	tint(next, f, UI_C_LIST_SECONDARY_FOREGROUND, UI_OPA_SECONDARY, false);
}

static lv_obj_t *make_row(lv_obj_t *parent, const struct fw89_row *r, bool f, bool sheet) {
	bool dim = r->dimmed;
	bool kv = r->second_line_large;
	bool menu = r->kind == FW89_ROW_MENU, dense = r->kind == FW89_ROW_DENSE;
	lv_obj_t *row = ui_row(parent, menu ? UI_SPACE_L : dense ? UI_SPACE_S : UI_SPACE_M);
	lv_obj_set_size(row, LV_PCT(100), ui_row_height_of(r));
	int pad = UI_PAD - (UI_MAX_W - UI_SCREEN_W) / 2;
	lv_obj_set_style_pad_left(row, pad, 0);
	lv_obj_set_style_pad_right(row, sheet ? pad : pad + UI_SCROLLBAR, 0);
	if (f)
		focus_bar(row, menu, true);

	if (r->kind == FW89_ROW_SECTION) {
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_bottom(row, 1, 0);
		lv_obj_t *l = ui_label(row, UI_T_CAPTION_STRONG, UI_C_TEXT2, r->label);
		lv_obj_set_flex_grow(l, 1);
		return row;
	}

	if (r->kind == FW89_ROW_NOTE) {
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_bottom(row, UI_SPACE_XS, 0);
		lv_obj_set_style_pad_right(row, pad, 0);
		lv_obj_t *l = ui_label(row, UI_T_CAPTION, UI_C_TEXT2, r->label);
		lv_obj_set_width(l, UI_SCREEN_W - 2 * UI_PAD);
		ui_label_wrap(l, 0);
		return row;
	}

	/* Leading part */
	const char *legend = r->number && r->number[0] == '\t' ? r->number : NULL;
	if (r->number && !legend) {
		lv_obj_t *n = ui_label(row, UI_T_CAPTION, UI_C_TEXT3, r->number);
		lv_obj_set_width(n, (UI_TYPE_CAPTION_SIZE * 13 + 5) / 10); /* 1.3 em */
		lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_RIGHT, 0);
		tint(n, f, UI_C_TEXT_TERTIARY, UI_OPA_SECONDARY, false);
	}
	int32_t app_px = menu ? UI_TILE : ui_icon_px(UI_IS_LIST);
	bool image = r->image && r->image_width && r->image_height && r->image_width <= image_side(r) &&
	             r->image_height <= image_side(r);
	lv_obj_t *app = image ? NULL : ui_app_icon(row, r->app_id, (unsigned)app_px, UI_C_MENU_ICON);
	if (app) {
		if (r->icon_as_wide_as_image) {
			lv_obj_set_parent(app, image_box(row, r));
			lv_obj_center(app);
		}
		tint(app, f, menu ? UI_C_MENU_ICON : UI_C_LIST_ICON, LV_OPA_COVER, dim);
	} else if (r->kind == FW89_ROW_MENU && r->icon != FW89_ICON_NONE) {
		lv_obj_t *tile = ui_box(row);
		lv_obj_set_size(tile, UI_TILE, UI_TILE);
		lv_obj_set_style_radius(tile, UI_RADIUS_M, 0);
		bg(tile, f, UI_C_ACCENT_SOFT, LV_OPA_COVER, UI_C_MENU_SELECTION_FOREGROUND, 41);
		lv_obj_t *ic = (r->app_id ? ui_icon_own : ui_icon)(
		        tile, r->icon | FW89_ICON_FILL, UI_IS_MENU, UI_C_MENU_ICON);
		lv_obj_center(ic);
		tint(ic, f, UI_C_MENU_ICON, LV_OPA_COVER, false);
	} else if (image) {
		row_image(row, r);
	} else if (r->icon != FW89_ICON_NONE) {
		lv_obj_t *box = r->icon_as_wide_as_image ? image_box(row, r) : row;
		bool lit = r->tail == UI_TAIL_SWITCH && r->on;
		lv_obj_t *ic = (r->app_id ? ui_icon_own : ui_icon)(box, r->icon | (lit ? FW89_ICON_FILL : 0),
		        dense ? UI_IS_INLINE : UI_IS_LIST, UI_C_TEXT2);
		if (box != row)
			lv_obj_center(ic);
		tint(ic, f,
		        lit              ? UI_C_SEMANTIC_SUCCESS
		        : r->accent_icon ? UI_C_ACCENT_SECONDARY
		                         : UI_C_LIST_ICON,
		        LV_OPA_COVER, dim);
	}

	/* Text */
	bool address = narrow_address(r, r->label) || narrow_address(r, r->second_line);
	/* A single line can take the remaining width directly. The launcher
	   keeps its text column for ui_menu_recolor(). */
	lv_obj_t *tx = row;
	if (menu || r->icon == FW89_ICON_NONE || r->second_line || r->usage_per_mille >= 0 ||
	        r->kind == FW89_ROW_SLIDER || r->kind == FW89_ROW_KEY) {
		tx = ui_col(row, 0);
		lv_obj_set_flex_grow(tx, 1);
		lv_obj_set_style_flex_cross_place(tx, LV_FLEX_ALIGN_START, 0);
	}
	if (r->kind == FW89_ROW_SLIDER) {
		lv_obj_t *line = ui_row(tx, UI_SPACE_S);
		lv_obj_set_width(line, LV_PCT(100));
		lv_obj_t *l = ui_label(line, UI_T_BODY, UI_C_TEXT, r->label);
		lv_obj_set_flex_grow(l, 1);
		tint(l, f, UI_C_LIST_FOREGROUND, LV_OPA_COVER, dim);
		lv_obj_t *v = ui_label(line, UI_T_CAPTION, UI_C_TEXT2, r->value);
		tint(v, f, UI_C_LIST_SECONDARY_FOREGROUND, UI_OPA_SECONDARY, dim);
		segments(tx, r->slider_level, r->slider_max, f);
	} else {
		enum ui_type lt = kv || dense                ? UI_T_CAPTION
		                  : r->kind == FW89_ROW_MENU ? UI_T_BODY_STRONG
		                                             : UI_T_BODY;
		/* Leave the tail visible without losing the end of a long translated label. */
		bool fits = r->tail == FW89_ROW_TAIL_TOGGLE || r->tail == FW89_ROW_TAIL_RADIO ||
		            r->tail == FW89_ROW_TAIL_ARROW;
		if (fits && r->label && lt == UI_T_BODY && !sheet && r->icon == FW89_ICON_NONE &&
		        !r->number) {
			int32_t room = UI_SCREEN_W - 2 * pad - UI_SCROLLBAR - UI_SPACE_M - UI_ICON_LIST;
			lv_point_t size;
			lv_text_get_size(&size, r->label, ui_font(lt), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
			if (size.x > room) {
				lv_text_get_size(&size, r->label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX,
				        LV_TEXT_FLAG_NONE);
				if (size.x <= room)
					lt = UI_T_CAPTION;
			}
		}
		if (narrow_address(r, r->label))
			lt = UI_T_SMALL;
		lv_obj_t *l = ui_label(tx, lt, UI_C_TEXT, r->label);
		if (tx == row)
			lv_obj_set_flex_grow(l, 1);
		else
			lv_obj_set_width(l, LV_PCT(100));
		tint(l, f,
		        kv     ? UI_C_LIST_SECONDARY_FOREGROUND
		        : menu ? UI_C_MENU_LABEL
		               : UI_C_LIST_FOREGROUND,
		        kv ? UI_OPA_SECONDARY : LV_OPA_COVER, dim);
		if (r->label_scrolls)
			data(l, f, true);
		if (r->kind == FW89_ROW_KEY) {
			if (r->second_line)
				key_line(tx, FW89_ICON_KEY_PRESS, r->second_line, f, dim || r->second_line_dimmed,
				        r->second_line_scrolls);
			key_line(tx, FW89_ICON_KEY_HOLD, r->value, f, dim || r->hold_line_dimmed,
			        r->second_line_scrolls);
		} else if (r->second_line) {
			lv_obj_t *s = ui_label(tx,
			        narrow_address(r, r->second_line) ? UI_T_SMALL : kv ? UI_T_BODY : UI_T_CAPTION, UI_C_TEXT2,
			        r->second_line);
			lv_obj_set_width(s, LV_PCT(100));
			enum ui_color c = kv ? UI_C_LIST_FOREGROUND : UI_C_LIST_SECONDARY_FOREGROUND;
			tint_to(s, f, c, menu ? UI_C_MENU_SELECTION_FOREGROUND : on_focus(c),
			        kv ? LV_OPA_COVER : UI_OPA_SECONDARY, dim || r->second_line_dimmed);
			if (r->second_line_scrolls)
				data(s, f, kv);
		}
		if (r->usage_per_mille >= 0)
			usage_bar(tx, r->usage_per_mille, f);
	}

	bool switches = r->tail == UI_TAIL_SWITCH;
	if (switches || legend || (r->key_hints && r->key_hint_count)) {
		lv_obj_t *group = ui_row(row, 1);
		if (switches)
			switch_state(group, r->on, f);
		int space = UI_SCREEN_W / 2;
		const char *key = legend ? legend + 1 : NULL;
		for (unsigned i = 0; key ? *key != 0 : i < r->key_hint_count; i++) {
			bool hold;
			char text[8];
			const char *label;
			size_t len;
			if (key) {
				hold = *key == '~';
				label = key + hold;
				len = strcspn(label, "\t");
				key = label + len;
				if (*key)
					key++;
			} else {
				const struct fw89_key_hint *hint = &r->key_hints[i];
				if (!hint->key)
					break;
				hold = hint->hold;
				label = hint->key;
				len = strlen(label);
			}
			if (!len || len >= sizeof(text))
				break;
			memcpy(text, label, len);
			text[len] = 0;
			lv_obj_t *box = ui_keycap(group, text, hold);
			space -= lv_obj_get_style_width(box, 0) + 1;
			if (space < 0) {
				lv_obj_delete(box);
				break;
			}
			record((struct paint){.o = box, .op = PAINT_FRAME});
			key_frame(box, f);
			tint(lv_obj_get_child(box, 0), f, UI_C_LIST_FOREGROUND, LV_OPA_COVER, false);
		}
	}
	/* Tail */
	switch (r->tail) {
		case FW89_TAIL_UPDATE: {
			lv_obj_t *ic = ui_icon(row, FW89_ICON_ARROW_UP, UI_IS_INLINE, UI_C_TEXT3);
			tint_to(ic, f, UI_C_ACCENT_SECONDARY, UI_C_LIST_SELECTION_ICON, LV_OPA_COVER, false);
			if (!r->value)
				break;
		}
		/* fall through */
		case FW89_ROW_TAIL_VALUE: {
			lv_obj_t *v = ui_label(row, UI_T_CAPTION, UI_C_TEXT2, r->value);
			lv_obj_set_style_max_width(v, LV_PCT(45), 0);
			lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
			lv_obj_set_width(v, LV_SIZE_CONTENT);
			tint(v, f, UI_C_LIST_SECONDARY_FOREGROUND, UI_OPA_SECONDARY, dim);
			break;
		}
		case FW89_ROW_TAIL_RADIO: {
			lv_obj_t *ic = ui_icon(row, r->on ? FW89_ICON_RADIO_BUTTON | FW89_ICON_FILL : FW89_ICON_CIRCLE,
			        UI_IS_INLINE, UI_C_TEXT3);
			tint(ic, f, r->on ? UI_C_TOGGLE_TRACK_ON : UI_C_TOGGLE_TRACK_OFF, LV_OPA_COVER, false);
			break;
		}
		case FW89_ROW_TAIL_TOGGLE: {
			lv_obj_t *ic = ui_icon(row,
			        r->on ? FW89_ICON_TOGGLE_RIGHT | FW89_ICON_FILL : FW89_ICON_TOGGLE_LEFT,
			        UI_IS_LIST, UI_C_TEXT3);
			tint(ic, f, r->on ? UI_C_TOGGLE_TRACK_ON : UI_C_TOGGLE_TRACK_OFF, LV_OPA_COVER, false);
			break;
		}
		case FW89_ROW_TAIL_ARROW: {
			if (address)
				break;
			lv_obj_t *ic = ui_icon(row, FW89_ICON_CARET_RIGHT, UI_IS_INLINE, UI_C_TEXT3);
			tint_to(ic, f, UI_C_TEXT_TERTIARY, UI_C_LIST_SELECTION_ICON, LV_OPA_COVER, false);
			break;
		}
		default:
			break;
	}
	return row;
}

lv_obj_t *ui_row_create_at(lv_obj_t *parent, const struct fw89_row *r, bool focused, bool sheet,
        int32_t x, int32_t y) {
	lv_display_t *d = lv_obj_get_display(parent);
	/* A screen build already lays out and invalidates the finished tree once. */
	if (!lv_display_is_invalidation_enabled(d)) {
		lv_obj_t *o = ui_row_create(parent, r, focused, sheet);
		lv_obj_set_pos(o, x, y);
		return o;
	}
	/* What was already pending redraws as it should; then the row, placed by its own layout. */
	lv_obj_update_layout(parent);
	lv_display_enable_invalidation(d, false);
	lv_obj_t *o = ui_row_create(parent, r, focused, sheet);
	lv_obj_set_pos(o, x, y);
	lv_obj_update_layout(o);
	lv_display_enable_invalidation(d, true);
	lv_obj_invalidate(o);
	return o;
}
