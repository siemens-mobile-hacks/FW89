/* SPDX-License-Identifier: MIT */
/*
 * List rows (doc/ui/README.md, "Lists"; the mockups' .rw): one or two lines, menu rows with an
 * icon tile, section captions and level sliders, normal or focused (the accent bar).
 */
#include "ui/core.h"

int32_t ui_row_height(int kind) {
	switch (kind) {
		case FW89_ROW_DOUBLE:
		case FW89_ROW_SLIDER:
			return UI_ROW_DOUBLE;
		case FW89_ROW_MENU:
			return UI_ROW_MENU;
		case FW89_ROW_SECTION:
			return UI_ROW_SECTION;
		default:
			return UI_ROW_SINGLE;
	}
}

/* Text colour of a part of the row: c normally, onAccent (at opa) on the focus bar. */
static void tint(lv_obj_t *o, bool focused, enum ui_color c, lv_opa_t opa, bool dim) {
	lv_opa_t o2 = focused ? opa : LV_OPA_COVER;
	if (dim)
		o2 = (lv_opa_t)(o2 / 2);
	ui_set_text_color(o, focused ? UI_C_ON_ACCENT : c, o2);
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
	ui_set_bg(row, UI_C_ACCENT, focused ? LV_OPA_COVER : LV_OPA_TRANSP);
	ui_set_bg(tile, focused ? UI_C_ON_ACCENT : UI_C_ACCENT_SOFT, focused ? 41 : LV_OPA_COVER);
	tint(lv_obj_get_child(tile, 0), focused, UI_C_ACCENT, LV_OPA_COVER, false);
	tint(lv_obj_get_child(text, 0), focused, UI_C_TEXT, LV_OPA_COVER, false);
	if (labels == 2)
		tint(lv_obj_get_child(text, 1), focused, UI_C_TEXT2, UI_OPA_SECONDARY, false);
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
		if (focused)
			ui_set_bg(s, UI_C_ON_ACCENT, i < level ? LV_OPA_COVER : 64);
		else
			ui_set_bg(s, i < level ? UI_C_ACCENT : UI_C_LINE, LV_OPA_COVER);
	}
}

static void usage_bar(lv_obj_t *parent, int per_mille, bool focused) {
	lv_obj_t *ub = ui_box(parent);
	lv_obj_set_size(ub, LV_PCT(100), 2);
	lv_obj_set_style_margin_top(ub, 2, 0);
	lv_obj_set_style_radius(ub, 1, 0);
	if (focused)
		ui_set_bg(ub, UI_C_ON_ACCENT, 64);
	else
		ui_set_bg(ub, UI_C_LINE, LV_OPA_COVER);
	lv_obj_t *fill = ui_box(ub);
	lv_obj_set_size(fill, LV_PCT(per_mille / 10), 2);
	lv_obj_set_style_radius(fill, 1, 0);
	ui_set_bg(fill, focused ? UI_C_ON_ACCENT : UI_C_TEXT2, LV_OPA_COVER);
}

static void free_dsc(lv_event_t *e) {
	lv_free(lv_event_get_user_data(e));
}

/* The row's picture on a raised square (the cover placeholder's, doc/ui/README.md "Covers"). */
static void row_image(lv_obj_t *row, const struct fw89_row *r) {
	lv_obj_t *tile = ui_box(row);
	lv_obj_set_size(tile, UI_COVER_THUMB, UI_COVER_THUMB);
	lv_obj_set_style_radius(tile, UI_RADIUS_S, 0);
	ui_set_bg(tile, UI_C_RAISED, LV_OPA_COVER);
	lv_image_dsc_t *dsc = lv_malloc_zeroed(sizeof(*dsc));
	LV_ASSERT_MALLOC(dsc);
	dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
	dsc->header.cf = LV_COLOR_FORMAT_RGB565;
	dsc->header.w = r->image_w;
	dsc->header.h = r->image_h;
	dsc->header.stride = (uint32_t)r->image_w * 2;
	dsc->data_size = (uint32_t)r->image_w * 2 * r->image_h;
	dsc->data = (const uint8_t *)r->image;
	lv_obj_t *img = lv_image_create(tile);
	lv_obj_add_event_cb(img, free_dsc, LV_EVENT_DELETE, dsc);
	lv_image_set_src(img, dsc);
	lv_obj_center(img);
}

lv_obj_t *ui_row_create(lv_obj_t *parent, const struct fw89_row *r, bool f, bool sheet) {
	bool dim = r->flags & FW89_ROW_DIM;
	bool kv = r->flags & FW89_ROW_KV;
	lv_obj_t *row = ui_row(parent, r->kind == FW89_ROW_MENU ? UI_SPACE_L : UI_SPACE_M);
	lv_obj_set_size(row, LV_PCT(100), ui_row_height(r->kind));
	lv_obj_set_style_pad_left(row, UI_PAD, 0);
	lv_obj_set_style_pad_right(row, sheet ? UI_PAD : UI_PAD + UI_SCROLLBAR, 0);
	if (f)
		ui_set_bg(row, UI_C_ACCENT, LV_OPA_COVER);

	if (r->kind == FW89_ROW_SECTION) {
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_bottom(row, 1, 0);
		lv_obj_t *l = ui_label(row, UI_T_CAPTION_STRONG, UI_C_TEXT2, r->label);
		lv_obj_set_flex_grow(l, 1);
		return row;
	}

	/* Leading part */
	if (r->kind == FW89_ROW_MENU && r->icon != FW89_ICON_NONE) {
		lv_obj_t *tile = ui_box(row);
		lv_obj_set_size(tile, UI_TILE, UI_TILE);
		lv_obj_set_style_radius(tile, UI_RADIUS_M, 0);
		if (f)
			ui_set_bg(tile, UI_C_ON_ACCENT, 41);
		else
			ui_set_bg(tile, UI_C_ACCENT_SOFT, LV_OPA_COVER);
		lv_obj_t *ic = ui_icon(tile, r->icon | FW89_ICON_FILL, UI_IS_MENU, UI_C_ACCENT);
		lv_obj_center(ic);
		if (f)
			ui_set_text_color(ic, UI_C_ON_ACCENT, LV_OPA_COVER);
	} else if (r->num) {
		lv_obj_t *n = ui_label(row, UI_T_CAPTION, UI_C_TEXT3, r->num);
		lv_obj_set_width(n, (UI_TYPE_CAPTION_SIZE * 13 + 5) / 10); /* 1.3 em */
		lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_RIGHT, 0);
		tint(n, f, UI_C_TEXT3, UI_OPA_SECONDARY, false);
	} else if (r->image && r->image_w && r->image_h && r->image_w <= UI_COVER_THUMB &&
	           r->image_h <= UI_COVER_THUMB) {
		row_image(row, r);
	} else if (r->icon != FW89_ICON_NONE) {
		lv_obj_t *box = row;
		if (r->flags & FW89_ROW_IMAGE) {
			box = ui_box(row);
			lv_obj_set_size(box, UI_COVER_THUMB, UI_COVER_THUMB);
		}
		lv_obj_t *ic = ui_icon(box, r->icon, UI_IS_LIST, UI_C_TEXT2);
		if (box != row)
			lv_obj_center(ic);
		tint(ic, f, r->flags & FW89_ROW_ACCENT ? UI_C_ACCENT : UI_C_TEXT2, LV_OPA_COVER, dim);
	}

	/* Text */
	lv_obj_t *tx = ui_col(row, 0);
	lv_obj_set_flex_grow(tx, 1);
	lv_obj_set_style_flex_cross_place(tx, LV_FLEX_ALIGN_START, 0);
	if (r->kind == FW89_ROW_SLIDER) {
		lv_obj_t *line = ui_row(tx, UI_SPACE_S);
		lv_obj_set_width(line, LV_PCT(100));
		lv_obj_t *l = ui_label(line, UI_T_BODY, UI_C_TEXT, r->label);
		lv_obj_set_flex_grow(l, 1);
		tint(l, f, UI_C_TEXT, LV_OPA_COVER, dim);
		lv_obj_t *v = ui_label(line, UI_T_CAPTION, UI_C_TEXT2, r->value);
		tint(v, f, UI_C_TEXT2, UI_OPA_SECONDARY, dim);
		segments(tx, r->level, r->max, f);
	} else {
		enum ui_type lt = kv ? UI_T_CAPTION : r->kind == FW89_ROW_MENU ? UI_T_BODY_STRONG : UI_T_BODY;
		/* Leave the switch visible without losing the end of a long translated label. */
		if (r->tail == FW89_TAIL_TOGGLE && r->label && lt == UI_T_BODY && !sheet &&
		        r->icon == FW89_ICON_NONE && !r->num) {
			int32_t room = UI_SCREEN_W - 2 * UI_PAD - UI_SCROLLBAR - UI_SPACE_M - UI_ICON_LIST;
			lv_point_t size;
			lv_text_get_size(&size, r->label, ui_font(lt), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
			if (size.x > room) {
				lv_text_get_size(&size, r->label, ui_font(UI_T_CAPTION), 0, 0, LV_COORD_MAX,
				        LV_TEXT_FLAG_NONE);
				if (size.x <= room)
					lt = UI_T_CAPTION;
			}
		}
		lv_obj_t *l = ui_label(tx, lt, UI_C_TEXT, r->label);
		lv_obj_set_width(l, LV_PCT(100));
		tint(l, f, kv ? UI_C_TEXT2 : UI_C_TEXT, kv ? UI_OPA_SECONDARY : LV_OPA_COVER, dim);
		if (r->flags & FW89_ROW_DATA)
			ui_label_data(l, f);
		if (r->sub) {
			lv_obj_t *s = ui_label(tx, kv ? UI_T_BODY : UI_T_CAPTION, UI_C_TEXT2, r->sub);
			lv_obj_set_width(s, LV_PCT(100));
			tint(s, f, kv ? UI_C_TEXT : UI_C_TEXT2, kv ? LV_OPA_COVER : UI_OPA_SECONDARY, dim);
			if (r->flags & FW89_ROW_DATA2)
				ui_label_data(s, f && kv);
		}
		if (r->usage >= 0)
			usage_bar(tx, r->usage, f);
	}

	/* Tail */
	switch (r->tail) {
		case FW89_TAIL_VALUE: {
			lv_obj_t *v = ui_label(row, UI_T_CAPTION, UI_C_TEXT2, r->value);
			lv_obj_set_style_max_width(v, LV_PCT(45), 0);
			lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
			lv_obj_set_width(v, LV_SIZE_CONTENT);
			tint(v, f, UI_C_TEXT2, UI_OPA_SECONDARY, dim);
			break;
		}
		case FW89_TAIL_RADIO: {
			lv_obj_t *ic = ui_icon(row, r->on ? FW89_ICON_RADIO_BUTTON | FW89_ICON_FILL : FW89_ICON_CIRCLE,
			        UI_IS_INLINE, UI_C_TEXT3);
			tint(ic, f, r->on ? UI_C_ACCENT : UI_C_TEXT3, LV_OPA_COVER, false);
			break;
		}
		case FW89_TAIL_TOGGLE: {
			lv_obj_t *ic = ui_icon(row,
			        r->on ? FW89_ICON_TOGGLE_RIGHT | FW89_ICON_FILL : FW89_ICON_TOGGLE_LEFT,
			        UI_IS_LIST, UI_C_TEXT3);
			tint(ic, f, r->on ? UI_C_ACCENT : UI_C_TEXT3, LV_OPA_COVER, false);
			break;
		}
		case FW89_TAIL_NEXT: {
			lv_obj_t *ic = ui_icon(row, FW89_ICON_CARET_RIGHT, UI_IS_INLINE, UI_C_TEXT3);
			tint(ic, f, UI_C_TEXT3, LV_OPA_COVER, false);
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
	lv_display_enable_invalidation(d, false);
	lv_obj_t *o = ui_row_create(parent, r, focused, sheet);
	lv_obj_set_pos(o, x, y);
	lv_display_enable_invalidation(d, true);
	lv_obj_invalidate(o);
	return o;
}
