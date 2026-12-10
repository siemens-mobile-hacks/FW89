/* SPDX-License-Identifier: MIT */
/*
 * The chrome (doc/ui/README.md): status bar, header and softkey bar, as in the mockups' .sb,
 * .hd and .sk.
 */
#include <stdio.h>

#include <fw89/bus.h>

#include "ui/core.h"

static uint16_t battery_icon(enum ui_color *c) {
	uint8_t b = ui_status.battery;
	*c = UI_C_TEXT;
	if (ui_status.charging) {
		*c = UI_C_OK;
		return FW89_ICON_BATTERY_CHARGING | FW89_ICON_FILL;
	}
	if (b <= 10) {
		*c = UI_C_DANGER;
		return FW89_ICON_BATTERY_WARNING | FW89_ICON_FILL;
	}
	if (b <= 25)
		return FW89_ICON_BATTERY_LOW | FW89_ICON_FILL;
	if (b <= 50)
		return FW89_ICON_BATTERY_MEDIUM | FW89_ICON_FILL;
	if (b <= 80)
		return FW89_ICON_BATTERY_HIGH | FW89_ICON_FILL;
	return FW89_ICON_BATTERY_FULL | FW89_ICON_FILL;
}

void ui_clock_text(char *buf, size_t len) {
	int h, m, wd, md, mo, y;
	ui_now(&h, &m, &wd, &md, &mo, &y);
	if (ui_status.h24)
		snprintf(buf, len, "%02d:%02d", h, m);
	else
		snprintf(buf, len, "%d:%02d %s", h % 12 ? h % 12 : 12, m, h < 12 ? "AM" : "PM");
}

/* The status bar's children are rebuilt on every update: it has at most seven. */
/* The signal (doc/ui/README.md, "Status bar"): four bars, the first ui_status.signal of them in
 * the text colour, the rest dim. Only while the stack runs: no SIM, no bars. */
static void signal_bars(lv_obj_t *bar) {
	int32_t px = ui_icon_px(UI_IS_STATUS);
	int32_t w = (px - 3) / 4;

	if (ui_status.registration == FW89_REG_OFF)
		return;
	lv_obj_t *g = ui_row(bar, 1);
	lv_obj_set_size(g, 4 * w + 3, px);
	lv_obj_set_flex_align(g, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END);
	for (int i = 0; i < 4; i++) {
		lv_obj_t *b = ui_box(g);
		lv_obj_set_size(b, w, px * (5 + 3 * i) / 14);
		ui_set_bg(b, i < ui_status.signal ? UI_C_TEXT : UI_C_TEXT2, LV_OPA_COVER);
	}
}

void ui_statusbar_update(lv_obj_t *bar) {
	bool clock = lv_obj_get_user_data(bar) != NULL;
	char buf[16];

	lv_obj_clean(bar);
	if (clock) {
		ui_clock_text(buf, sizeof(buf));
		lv_obj_t *c = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_TEXT, buf);
		lv_obj_set_flex_grow(c, 1);
	} else if (ui_status.registration != FW89_REG_OFF && ui_status.operator[0]) {
		/* The idle screen: the network's name where the clock is elsewhere. */
		lv_obj_t *c = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_TEXT, ui_status.operator);
		lv_obj_set_flex_grow(c, 1);
	} else {
		lv_obj_set_flex_grow(ui_box(bar), 1);
	}
	signal_bars(bar);
	if (ui_status.playing >= 0)
		ui_icon(bar, (ui_status.playing ? FW89_ICON_PLAY : FW89_ICON_PAUSE) | FW89_ICON_FILL,
		        UI_IS_STATUS, UI_C_TEXT);
	if (ui_status.locked)
		ui_icon(bar, FW89_ICON_LOCK_SIMPLE | FW89_ICON_FILL, UI_IS_STATUS, UI_C_TEXT);
	if (ui_status.card)
		ui_icon(bar, FW89_ICON_SIM_CARD | FW89_ICON_FILL, UI_IS_STATUS, UI_C_TEXT);
	if (!UI_DENSITY_COMPACT) {
		snprintf(buf, sizeof(buf), "%u%%", ui_status.battery);
		ui_label(bar, UI_T_CAPTION_STRONG, UI_C_TEXT, buf);
	}
	enum ui_color bc;
	uint16_t bi = battery_icon(&bc);
	ui_icon(bar, bi, UI_IS_STATUS, bc);
}

lv_obj_t *ui_statusbar_create(lv_obj_t *parent, bool clock) {
	lv_obj_t *bar = ui_row(parent, UI_SPACE_XS);
	lv_obj_set_size(bar, UI_SCREEN_W, UI_BAR_STATUS);
	lv_obj_set_pos(bar, 0, 0);
	lv_obj_set_style_pad_hor(bar, UI_PAD, 0);
	lv_obj_set_user_data(bar, clock ? bar : NULL);
	ui_statusbar_update(bar);
	return bar;
}

lv_obj_t *ui_header_create(lv_obj_t *parent, const char *title, bool data, const char *pill,
        lv_obj_t **counter) {
	lv_obj_t *hd = ui_row(parent, UI_SPACE_S);
	lv_obj_set_size(hd, UI_SCREEN_W, UI_BAR_HEADER);
	lv_obj_set_pos(hd, 0, UI_BAR_STATUS);
	lv_obj_set_style_pad_hor(hd, UI_PAD, 0);
	lv_obj_set_style_border_side(hd, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_set_style_border_width(hd, 1, 0);
	lv_obj_set_style_border_color(hd, ui_color(UI_C_LINE), 0);
	lv_obj_t *t = ui_label(hd, UI_T_TITLE, UI_C_TEXT, title);
	lv_obj_set_flex_grow(t, 1);
	if (data)
		ui_label_data(t, false);
	lv_obj_t *cnt = ui_label(hd, UI_T_CAPTION, UI_C_TEXT2, "");
	lv_obj_set_hidden(cnt, true);
	if (counter)
		*counter = cnt;
	if (pill) {
		lv_obj_t *p = ui_label(hd, UI_T_CAPTION_STRONG, UI_C_ON_ACCENT, pill);
		ui_set_bg(p, UI_C_ACCENT, LV_OPA_COVER);
		lv_obj_set_style_radius(p, UI_RADIUS_S, 0);
		lv_obj_set_style_pad_hor(p, UI_SPACE_S, 0);
	}
	return hd;
}

void ui_softkeys_set(lv_obj_t *bar, const char *left, uint16_t icon, const char *right) {
	lv_label_set_text(lv_obj_get_child(bar, 0), left ? left : "");
	lv_obj_t *ic = lv_obj_get_child(bar, 1);
	if (icon == FW89_ICON_NONE) {
		lv_label_set_text(ic, "");
	} else {
		ui_icon_set(ic, icon | FW89_ICON_FILL);
	}
	lv_label_set_text(lv_obj_get_child(bar, 2), right ? right : "");
}

lv_obj_t *ui_softkeys_create(lv_obj_t *parent, const char *left, uint16_t icon, const char *right) {
	int32_t col = (UI_SCREEN_W - 2 * UI_PAD - UI_ICON_INLINE - 2 * UI_SPACE_S) / 2;
	lv_obj_t *bar = ui_row(parent, UI_SPACE_S);
	lv_obj_set_size(bar, UI_SCREEN_W, UI_BAR_SOFTKEY);
	lv_obj_set_pos(bar, 0, UI_SCREEN_H - UI_BAR_SOFTKEY);
	lv_obj_set_style_pad_hor(bar, UI_PAD, 0);
	ui_set_bg(bar, UI_C_BAR, LV_OPA_COVER);
	lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
	lv_obj_set_style_border_width(bar, 1, 0);
	lv_obj_set_style_border_color(bar, ui_color(UI_C_LINE), 0);
	lv_obj_t *l = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_TEXT, "");
	lv_obj_set_width(l, col);
	ui_icon(bar, FW89_ICON_NONE, UI_IS_INLINE, UI_C_TEXT);
	lv_obj_t *r = ui_label(bar, UI_T_CAPTION_STRONG, UI_C_TEXT, "");
	lv_obj_set_width(r, col);
	lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_RIGHT, 0);
	ui_softkeys_set(bar, left, icon, right);
	return bar;
}

lv_obj_t *ui_keycap(lv_obj_t *parent, const char *text, bool hold) {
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
