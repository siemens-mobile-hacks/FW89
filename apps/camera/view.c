/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <stdio.h>
#include <string.h>

#include "prefs.h"
#include "view.h"

static bool wide(void) {
	return fw89_theme_size(FW89_SIZE_SCREEN_W) >= 208;
}

void camera_layout(struct camera_layout *l, unsigned pic_w, unsigned pic_h) {
	bool square = fw89_display_is_square();
	int w = fw89_theme_size(FW89_SIZE_SCREEN_W);
	int h = fw89_theme_size(FW89_SIZE_SCREEN_H) - fw89_theme_size(FW89_SIZE_STATUS_BAR_HEIGHT) -
	        fw89_theme_size(FW89_SIZE_SOFTKEY_BAR_HEIGHT);
	*l = (struct camera_layout){.body_w = w, .body_h = h, .band = wide() ? 28 : square ? 15 : 17};
	int strip = wide() ? 50 : 21;
	l->w = w;
	l->h = (int)((unsigned)w * pic_h / pic_w);
	if (l->h > h) {
		l->h = h;
		l->w = (int)((unsigned)h * pic_w / pic_h);
	}
	l->x = (w - l->w) / 2;
	l->y = h - l->h;
	l->glass = l->y < l->band;
	if (l->y >= l->band + strip) {
		l->strip = strip;
		l->y = l->band + (l->y - l->band - strip) / 2;
	}
}

const char *camera_zoom_name(unsigned tenths, char *buf, size_t len) {
	if (tenths % 10)
		snprintf(buf, len, "%u.%u×", tenths / 10, tenths % 10);
	else
		snprintf(buf, len, "%u×", tenths / 10);
	return buf;
}

const char *camera_exposure_name(int level, char *buf, size_t len) {
	snprintf(buf, len, "%s%d", level > 0 ? "+" : level < 0 ? "−" : "", level < 0 ? -level : level);
	return buf;
}

/* --- The Photo/Video line ------------------------------------------------------------------- */

static void tab(fw89_screen *s, fw89_element band, int x, int width, int height, uint16_t icon,
        const char *name, bool on) {
	int text = wide() ? FW89_TEXT_BODY_STRONG : FW89_TEXT_CAPTION;
	int color = on ? FW89_COLOR_TEXT_ON_ACCENT : FW89_COLOR_TEXT;
	int pill = height - (wide() ? 6 : fw89_display_is_square() ? 0 : 2);
	fw89_element box = fw89_panel_add_box(s, band,
	        FW89_ELEMENT_ROW | FW89_ELEMENT_ALIGN_CENTER |
	                (on ? FW89_ELEMENT_CARD | FW89_ELEMENT_SELECTED | FW89_ELEMENT_COMPACT : 0),
	        FW89_GAP_S);
	fw89_element_place_at(s, box, x, (height - pill) / 2, width, pill);
	fw89_panel_add_icon(s, box, 0, icon, FW89_ICON_SIZE_INLINE, color);
	fw89_panel_add_text(s, box, 0, text, color, name);
}

static void caret(fw89_screen *s, fw89_element band, int x, int width, int height, uint16_t icon) {
	fw89_element box = fw89_panel_add_box(s, band, FW89_ELEMENT_ROW | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
	fw89_element_place_at(s, box, x, 0, width, height);
	fw89_panel_add_icon(s, box, 0, icon, FW89_ICON_SIZE_SMALL, FW89_COLOR_TEXT);
}

static void tabs(fw89_screen *s, fw89_element band, const struct camera_layout *l, bool video) {
	int edge = wide() ? 24 : 12, tabw = (l->body_w - 2 * edge) / 2;
	caret(s, band, 0, edge, l->band, FW89_ICON_CARET_LEFT);
	tab(s, band, edge, tabw, l->band, FW89_ICON_CAMERA | (video ? 0 : FW89_ICON_FILL),
	        fw89_tr("camera.photo"), !video);
	tab(s, band, edge + tabw, tabw, l->band, FW89_ICON_FILM_STRIP | (video ? FW89_ICON_FILL : 0),
	        fw89_tr("camera.video"), video);
	caret(s, band, l->body_w - edge, edge, l->band, FW89_ICON_CARET_RIGHT);
}

static const char *time_text(uint32_t seconds, char *buf, size_t len) {
	snprintf(buf, len, "%u:%02u", (unsigned)(seconds / 60), (unsigned)(seconds % 60));
	return buf;
}

static fw89_element recording(fw89_screen *s, fw89_element band, const struct camera_layout *l,
        const struct camera_look *look) {
	char text[16];
	fw89_element row = fw89_panel_add_box(s, band, FW89_ELEMENT_ROW | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_S);
	fw89_element_place_at(s, row, 0, 0, l->body_w, l->band);
	fw89_panel_add_icon(s, row, 0, FW89_ICON_CIRCLE | FW89_ICON_FILL, FW89_ICON_SIZE_SMALL, FW89_COLOR_DANGER);
	fw89_element time =
	        fw89_panel_add_text(s, row, 0, wide() ? FW89_TEXT_BODY_STRONG : FW89_TEXT_CAPTION_STRONG,
	                FW89_COLOR_TEXT, time_text(look->seconds, text, sizeof(text)));
	if (look->muted)
		fw89_panel_add_text(s, row, 0, FW89_TEXT_CAPTION, FW89_COLOR_WARNING, fw89_tr("camera.no_sound"));
	return time;
}

void camera_view_time(fw89_screen *s, const struct camera_view *v, uint32_t seconds) {
	char text[16];
	fw89_element_set_text(s, v->time, time_text(seconds, text, sizeof(text)));
}

/* --- The values ------------------------------------------------------------------------------ */

enum value {
	ZOOM,
	EXPOSURE,
	FLASH,
	VALUES
};

static const char *const names[] = {
        [ZOOM] = "camera.zoom", [EXPOSURE] = "camera.exposure", [FLASH] = "camera.flash"};
static const char *const keys[] = {[ZOOM] = "", [EXPOSURE] = "2/8", [FLASH] = "*"};
static const uint16_t icons[] = {[ZOOM] = FW89_ICON_MAGNIFYING_GLASS_PLUS,
        [EXPOSURE] = FW89_ICON_SUN,
        [FLASH] = FW89_ICON_LIGHTNING};

static bool changed(const struct camera_look *look, enum value v) {
	return v == ZOOM       ? look->zoom != 10
	       : v == EXPOSURE ? look->exposure != 0
	                       : look->flash_mode != FW89_CAMERA_FLASH_AUTO;
}

static const char *value_text(const struct camera_look *look, enum value v, char *buf, size_t len) {
	static const char *const modes[] = {[FW89_CAMERA_FLASH_OFF] = "camera.flash_off",
	        [FW89_CAMERA_FLASH_ON] = "camera.flash_on",
	        [FW89_CAMERA_FLASH_AUTO] = "camera.flash_auto"};
	if (v == ZOOM)
		return camera_zoom_name(look->zoom, buf, len);
	if (v == EXPOSURE)
		return camera_exposure_name(look->exposure, buf, len);
	return fw89_tr(!wide() && look->flash_mode == FW89_CAMERA_FLASH_AUTO ? "camera.flash_auto_short"
	                                                                     : modes[look->flash_mode]);
}

static int text_width(int style, const char *text) {
	return fw89_text_part_width(style, text, strlen(text));
}

static void text_at(
        fw89_screen *s, fw89_element box, int x, int height, int style, int color, const char *text) {
	fw89_element el = fw89_panel_add_text(s, box, 0, style, color, text);
	fw89_element_place_at(s, el, x, (height - fw89_text_line_height(style)) / 2, 0, 0);
}

static void icon_at(fw89_screen *s, fw89_element box, int x, int y, uint16_t icon, int color) {
	fw89_element el = fw89_panel_add_icon(s, box, 0, icon, FW89_ICON_SIZE_SMALL, color);
	fw89_element_place_at(s, el, x, y, 0, 0);
}

/* The keys that change a value: Up and Down one above the other, or their digits. */
static int key_width(enum value v) {
	return v == ZOOM ? fw89_theme_size(FW89_SIZE_ICON_SMALL) : text_width(FW89_TEXT_CAPTION, keys[v]);
}

static void key_at(fw89_screen *s, fw89_element box, int x, int height, enum value v) {
	if (v != ZOOM) {
		text_at(s, box, x, height, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, keys[v]);
		return;
	}
	int y = (height - fw89_theme_size(FW89_SIZE_ICON_SMALL)) / 2, apart = wide() ? 4 : 2;
	icon_at(s, box, x, y - apart, FW89_ICON_CARET_UP, FW89_COLOR_TEXT_SECONDARY);
	icon_at(s, box, x, y + apart, FW89_ICON_CARET_DOWN, FW89_COLOR_TEXT_SECONDARY);
}

/* Key, icon and value in a line from x. */
static void small_value(fw89_screen *s, fw89_element box, int x, int height,
        const struct camera_look *look, enum value v) {
	char text[CAMERA_VALUE_SIZE];
	int icon = fw89_theme_size(FW89_SIZE_ICON_SMALL), gap = fw89_theme_gap(FW89_GAP_XS);
	int color = changed(look, v) ? FW89_COLOR_ACCENT : FW89_COLOR_TEXT;
	key_at(s, box, x, height, v);
	x += key_width(v) + gap;
	icon_at(s, box, x, (height - icon) / 2, icons[v], color);
	text_at(s, box, x + icon + gap, height, FW89_TEXT_CAPTION, color,
	        value_text(look, v, text, sizeof(text)));
}

static int small_width(const struct camera_look *look, enum value v) {
	char text[CAMERA_VALUE_SIZE];
	return key_width(v) + fw89_theme_size(FW89_SIZE_ICON_SMALL) + 2 * fw89_theme_gap(FW89_GAP_XS) +
	       text_width(FW89_TEXT_CAPTION, value_text(look, v, text, sizeof(text)));
}

/* Key and name above, the value below: a cell of the strip on a large screen. */
static int name_width(enum value v) {
	return key_width(v) + fw89_theme_gap(FW89_GAP_XS) +
	       text_width(FW89_TEXT_CAPTION, fw89_tr(names[v]));
}

static void large_value(fw89_screen *s, fw89_element cell, int width, int height,
        const struct camera_look *look, enum value v) {
	char buf[CAMERA_VALUE_SIZE];
	const char *text = value_text(look, v, buf, sizeof(buf));
	int name = fw89_text_line_height(FW89_TEXT_CAPTION), value = fw89_text_line_height(FW89_TEXT_BODY_STRONG);
	int top = (height - name - value) / 2, x = (width - name_width(v)) / 2;
	fw89_element box = fw89_panel_add_box(s, cell, 0, FW89_GAP_0);
	fw89_element_place_at(s, box, 0, top, width, name);
	key_at(s, box, x, name, v);
	text_at(s, box, x + key_width(v) + fw89_theme_gap(FW89_GAP_XS), name, FW89_TEXT_CAPTION,
	        FW89_COLOR_TEXT_SECONDARY, fw89_tr(names[v]));
	box = fw89_panel_add_box(s, cell, 0, FW89_GAP_0);
	fw89_element_place_at(s, box, 0, top + name, width, value);
	text_at(s, box, (width - text_width(FW89_TEXT_BODY_STRONG, text)) / 2, value,
	        FW89_TEXT_BODY_STRONG, changed(look, v) ? FW89_COLOR_ACCENT : FW89_COLOR_TEXT, text);
}

static bool with_flash(const struct camera_look *look) {
	return look->flash && !look->video;
}

/* The values side by side, each as wide as it needs and an equal share of the rest. */
static void strip(fw89_screen *s, const struct camera_layout *l, const struct camera_look *look) {
	static uint16_t line[64];
	int count = with_flash(look) ? VALUES : FLASH, spare = l->body_w, x = 0, widths[VALUES];
	fw89_element box = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, 0, FW89_GAP_0);
	fw89_element_place_at(s, box, 0, l->body_h - l->strip, l->body_w, l->strip);
	for (int v = 0; v < count; v++) {
		widths[v] = wide() ? name_width((enum value)v) : small_width(look, (enum value)v);
		spare -= widths[v];
	}
	for (size_t i = 0; i < sizeof(line) / sizeof(line[0]); i++)
		line[i] = fw89_theme_color(FW89_COLOR_DIVIDER);
	for (int v = 0; v < count; v++) {
		int width = v + 1 < count ? widths[v] + spare / count : l->body_w - x;
		if (v) {
			fw89_element edge = fw89_panel_add_image(s, box, 0, line, 1, l->strip, 1);
			fw89_element_place_at(s, edge, x, 0, 0, 0);
		}
		fw89_element cell = fw89_panel_add_box(s, box, 0, FW89_GAP_0);
		fw89_element_place_at(s, cell, x, 0, width, l->strip);
		if (wide())
			large_value(s, cell, width, l->strip, look, (enum value)v);
		else
			small_value(s, cell, (width - widths[v]) / 2, l->strip, look, (enum value)v);
		x += width;
	}
}

/* Over the picture there is room for two: the zoom, and what differs from the usual. */
static void chip(fw89_screen *s, const struct camera_layout *l, const struct camera_look *look,
        enum value v, bool right) {
	int margin = fw89_theme_gap(FW89_GAP_XS), pad = fw89_theme_gap(FW89_GAP_S);
	int width = small_width(look, v) + 2 * pad;
	/* At the picture's edges, or the screen's if two may not fit between those. */
	int side = l->w * 4 >= l->body_w * 3 ? l->x : 0;
	int height = fw89_text_line_height(FW89_TEXT_CAPTION) + (wide() ? 4 : 2);
	fw89_element box = fw89_panel_add_box(s, FW89_ELEMENT_ROOT,
	        FW89_ELEMENT_CARD | FW89_ELEMENT_SEE_THROUGH | FW89_ELEMENT_COMPACT | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
	fw89_element_place_at(s, box, right ? l->body_w - side - margin - width : side + margin,
	        l->body_h - margin - height, width, height);
	/* Inside the card's padding of a pixel above and below. */
	small_value(s, box, pad, height - 2, look, v);
}

static void chips(fw89_screen *s, const struct camera_layout *l, const struct camera_look *look) {
	chip(s, l, look, ZOOM, false);
	if (changed(look, EXPOSURE))
		chip(s, l, look, EXPOSURE, true);
	else if (with_flash(look))
		chip(s, l, look, FLASH, true);
}

/* What is recorded, and the zoom while it isn't 1×. */
static void recording_values(
        fw89_screen *s, const struct camera_layout *l, const struct camera_look *look) {
	bool zoom = changed(look, ZOOM);
	if (!l->strip) {
		if (zoom)
			chip(s, l, look, ZOOM, false);
		return;
	}
	int format = text_width(FW89_TEXT_CAPTION, look->format), gap = fw89_theme_gap(FW89_GAP_M);
	int width = format + (zoom ? gap + small_width(look, ZOOM) : 0), x = (l->body_w - width) / 2;
	fw89_element box = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, 0, FW89_GAP_0);
	fw89_element_place_at(s, box, 0, l->body_h - l->strip, l->body_w, l->strip);
	text_at(s, box, x, l->strip, FW89_TEXT_CAPTION, FW89_COLOR_TEXT_SECONDARY, look->format);
	if (zoom)
		small_value(s, box, x + format + gap, l->strip, look, ZOOM);
}

/* --- The screen ------------------------------------------------------------------------------ */

static void message(fw89_screen *s, const struct camera_layout *l, const char *text) {
	int pad = fw89_theme_gap(FW89_GAP_XS), width = l->body_w - 2 * fw89_theme_size(FW89_SIZE_SIDE_PADDING);
	int lines = fw89_text_count_wrapped_lines(FW89_TEXT_CAPTION, text, width, NULL);
	int height = (lines > 3 ? 3 : lines) * fw89_text_line_height(FW89_TEXT_CAPTION) + 2 * pad;
	fw89_element box = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, FW89_ELEMENT_SEE_THROUGH | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
	fw89_element_place_at(s, box, 0, l->y + l->h - height, l->body_w, height);
	fw89_element in = fw89_panel_add_box(s, box, FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_0);
	fw89_element_place_at(s, in, (l->body_w - width) / 2, pad, width, height - 2 * pad);
	fw89_panel_add_text(s, in, FW89_ELEMENT_WRAP | FW89_ELEMENT_ALIGN_CENTER, FW89_TEXT_CAPTION, FW89_COLOR_TEXT, text);
}

void camera_view_build(fw89_screen *s, const struct camera_layout *l,
        const struct camera_look *look, struct camera_view *v) {
	fw89_screen_set_layout(s, FW89_SCREEN_LAYOUT_NO_PADDING);
	fw89_screen_set_panel(s, FW89_GAP_0);
	v->image = fw89_panel_add_image(s, FW89_ELEMENT_ROOT, 0, look->pixels, l->w, l->h, l->w);
	fw89_element_place_at(s, v->image, l->x, l->y, 0, 0);
	fw89_element band = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, l->glass ? FW89_ELEMENT_SEE_THROUGH : 0, FW89_GAP_0);
	fw89_element_place_at(s, band, 0, 0, l->body_w, l->band);
	v->time = -1;
	if (look->recording)
		v->time = recording(s, band, l, look);
	else
		tabs(s, band, l, look->video);
	if (look->recording) {
		recording_values(s, l, look);
	} else if (l->strip) {
		strip(s, l, look);
	} else if (!look->message) {
		chips(s, l, look);
	}
	if (look->message)
		message(s, l, look->message);
}

/* --- Help ------------------------------------------------------------------------------------ */

struct hint {
	const char *keys; /* or two icons */
	uint16_t icon, icon2;
	const char *text;
};

static bool help_flash;

static void help_row(fw89_screen *s, const struct hint *h, int width) {
	fw89_element row = fw89_panel_add_box(s, FW89_ELEMENT_ROOT, FW89_ELEMENT_ROW | FW89_ELEMENT_FILL, FW89_GAP_M);
	fw89_element box = fw89_panel_add_box(s, row, FW89_ELEMENT_ROW | FW89_ELEMENT_ALIGN_CENTER, FW89_GAP_S);
	fw89_element_set_width(s, box, width);
	if (h->keys)
		fw89_panel_add_text(s, box, 0, FW89_TEXT_BODY_STRONG, FW89_COLOR_ACCENT, h->keys);
	else
		fw89_panel_add_icon(s, box, 0, h->icon, FW89_ICON_SIZE_INLINE, FW89_COLOR_ACCENT);
	if (h->icon2)
		fw89_panel_add_icon(s, box, 0, h->icon2, FW89_ICON_SIZE_INLINE, FW89_COLOR_ACCENT);
	fw89_element text = fw89_panel_add_box(s, row, FW89_ELEMENT_GROW, FW89_GAP_0);
	fw89_panel_add_text(s, text, FW89_ELEMENT_WRAP, FW89_TEXT_BODY, FW89_COLOR_TEXT, fw89_tr(h->text));
}

static void help_build(fw89_screen *s) {
	static const struct hint hints[] = {
	        {NULL, FW89_ICON_CARET_LEFT, FW89_ICON_CARET_RIGHT, "camera.help_switch"},
	        {NULL, FW89_ICON_CARET_UP, FW89_ICON_CARET_DOWN, "camera.help_zoom"},
	        {"2 8", 0, 0, "camera.help_exposure"},
	        {"*", 0, 0, "camera.help_flash"},
	        {NULL, FW89_ICON_CIRCLE | FW89_ICON_FILL, 0, "camera.help_shutter"},
	};
	fw89_screen_set_title(s, fw89_tr("camera.help"));
	fw89_screen_set_panel(s, fw89_display_is_square() ? FW89_GAP_0 : wide() ? FW89_GAP_L : FW89_GAP_S);
	for (unsigned i = 0; i < sizeof(hints) / sizeof(hints[0]); i++)
		if (help_flash || i != 3)
			help_row(s, &hints[i], wide() ? 44 : 30);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

void camera_help_push(fw89_app *app, bool flash) {
	static const struct fw89_screen_definition def = {
	        .id = "help", .build = help_build, .key = camera_prefs_key};
	help_flash = flash;
	fw89_screen_push(app, &def, NULL);
}
