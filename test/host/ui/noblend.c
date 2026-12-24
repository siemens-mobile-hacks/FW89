/* SPDX-License-Identifier: MIT */
/*
 * No anti-aliased text or icon pixels on a pixel density (D35): every glyph of every
 * compact text style (with its CJK fallback) and of every icon font is drawn by LVGL in the
 * theme's text colours on the theme's backgrounds, screen by screen, and each screen may hold only
 * those two colours. Also checks that each font, and the fallback a glyph comes from, is 1 bpp.
 *
 *   ui_noblend_<board>      exit status 1 on any blended pixel
 */
#include <stdio.h>
#include <stdlib.h>

#include "lvgl.h"
#include "ui_assert.h"
#include "ui_fonts.h"
#include "ui/scheme.h"

#define BUF_ROWS 44

static uint16_t fb[UI_SCREEN_W * UI_SCREEN_H];
static uint16_t buf[UI_SCREEN_W * BUF_ROWS];
static lv_display_t *disp;
static lv_obj_t *scr, *label;
static int failures;

void ui_assert_failed(void) {
	fprintf(stderr, "ui_noblend: LVGL assert\n");
	abort();
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
	const uint16_t *p = (const uint16_t *)px;
	for (int32_t y = a->y1; y <= a->y2; y++)
		for (int32_t x = a->x1; x <= a->x2; x++)
			fb[y * UI_SCREEN_W + x] = *p++;
	lv_display_flush_ready(d);
}

static const struct {
	const char *name;
	const lv_font_t *font;
	int size;
} fonts[] = {
	{"terminal", &ui_font_terminal, 8},
	{"caption", UI_FONT_CAPTION, UI_TYPE_CAPTION_SIZE},
	{"captionStrong", UI_FONT_CAPTION_STRONG, UI_TYPE_CAPTION_STRONG_SIZE},
	{"body", UI_FONT_BODY, UI_TYPE_BODY_SIZE},
	{"bodyStrong", UI_FONT_BODY_STRONG, UI_TYPE_BODY_STRONG_SIZE},
	{"title", UI_FONT_TITLE, UI_TYPE_TITLE_SIZE},
	{"headline", UI_FONT_HEADLINE, UI_TYPE_HEADLINE_SIZE},
	{"display", UI_FONT_DISPLAY, UI_TYPE_DISPLAY_SIZE},
	{"icon status", UI_FONT_ICON_STATUS, UI_ICON_STATUS},
	{"icon inline", UI_FONT_ICON_INLINE, UI_ICON_INLINE},
	{"icon list", UI_FONT_ICON_LIST, UI_ICON_LIST},
	{"icon menu", UI_FONT_ICON_MENU, UI_ICON_MENU},
	{"icon hero", UI_FONT_ICON_HERO, UI_ICON_HERO},
};

/* Text colour on background: the pairs the UI draws text and icons in. */
static const struct {
	enum ui_color fg, bg;
} pairs[] = {
	{UI_C_TEXT, UI_C_BG},
	{UI_C_TEXT2, UI_C_SURFACE},
	{UI_C_TEXT3, UI_C_RAISED},
	{UI_C_ACCENT, UI_C_BAR},
	{UI_C_ON_ACCENT, UI_C_ACCENT},
};

static size_t put_utf8(char *s, uint32_t cp) {
	if (cp < 0x80) {
		s[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		s[0] = (char)(0xC0 | cp >> 6);
		s[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	s[0] = (char)(0xE0 | cp >> 12);
	s[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
	s[2] = (char)(0x80 | (cp & 0x3F));
	return 3;
}

static bool one_bpp(const lv_font_t *f) {
	const lv_font_fmt_txt_dsc_t *d = f->dsc;
	return f->get_glyph_bitmap == lv_font_get_bitmap_fmt_txt && d && d->bpp == 1;
}

/* Draws text in every colour pair; returns the number of glyph pixels seen. */
static unsigned long check_screen(const char *font_name, const lv_font_t *font, const char *text,
        uint32_t first, uint32_t last) {
	unsigned long ink = 0;
	for (int t = 0; t < 2; t++) {
		uint32_t palette[UI_C_COUNT];
		ui_scheme_builtin_palette(0, t, palette);
		for (size_t p = 0; p < sizeof(pairs) / sizeof(pairs[0]); p++) {
			lv_color_t fg = lv_color_hex(palette[pairs[p].fg] & 0xFFFFFF);
			lv_color_t bg = lv_color_hex(palette[pairs[p].bg] & 0xFFFFFF);
			uint16_t fg16 = lv_color_to_u16(fg), bg16 = lv_color_to_u16(bg);
			lv_obj_set_style_bg_color(scr, bg, 0);
			lv_obj_set_style_text_font(label, font, 0);
			lv_obj_set_style_text_color(label, fg, 0);
			lv_label_set_text(label, text);
			lv_obj_update_layout(scr);
			if (lv_obj_get_height(label) > UI_SCREEN_H) {
				printf("FAIL %s U+%04lX-U+%04lX: %ld px of text don't fit the screen\n",
				        font_name, (unsigned long)first, (unsigned long)last,
				        (long)lv_obj_get_height(label));
				failures++;
			}
			lv_refr_now(disp);
			unsigned long other = 0, mine = 0;
			for (size_t i = 0; i < sizeof(fb) / sizeof(fb[0]); i++) {
				if (fb[i] == fg16)
					mine++;
				else if (fb[i] != bg16)
					other++;
			}
			if (other) {
				printf("FAIL %s U+%04lX-U+%04lX, theme %d pair %zu: %lu blended pixels\n",
				        font_name, (unsigned long)first, (unsigned long)last, t, p, other);
				failures++;
			}
			ink += mine;
		}
	}
	return ink;
}

static void check_font(const char *name, const lv_font_t *font, int size) {
	static char text[8192];
	/* A glyph may be up to 1.5 times the size wide (CJK fallback at 12 px in 10 px text). */
	int per_screen = (UI_SCREEN_W * 2 / (size * 3)) * (UI_SCREEN_H / lv_font_get_line_height(font));
	unsigned long glyphs = 0, ink = 0;
	if (!one_bpp(font)) {
		printf("FAIL %s is not a 1 bpp font\n", name);
		failures++;
		return;
	}
	uint32_t cp = 0x20, first = 0;
	size_t len = 0;
	int n = 0;
	for (; cp <= 0xFFFF; cp++) {
		lv_font_glyph_dsc_t g;
		if (!lv_font_get_glyph_dsc(font, &g, cp, 0) || !g.resolved_font)
			continue;
		if (!one_bpp(g.resolved_font)) {
			printf("FAIL %s U+%04lX comes from a font that is not 1 bpp\n", name,
			        (unsigned long)cp);
			failures++;
			continue;
		}
		if (cp == ' ' || cp == 0xA0 || cp == 0x3000)
			continue;
		if (!n)
			first = cp;
		len += put_utf8(text + len, cp);
		glyphs++;
		if (++n == per_screen) {
			text[len] = '\0';
			ink += check_screen(name, font, text, first, cp);
			len = 0;
			n = 0;
		}
	}
	if (n) {
		text[len] = '\0';
		ink += check_screen(name, font, text, first, 0xFFFF);
	}
	if (!glyphs || !ink) {
		printf("FAIL %s: nothing drawn\n", name);
		failures++;
	}
	printf("ui_noblend: %-14s %5lu glyphs, %lu ink pixels\n", name, glyphs, ink);
}

int main(void) {
	lv_init();
	disp = lv_display_create(UI_SCREEN_W, UI_SCREEN_H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush);
	scr = lv_screen_active();
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(scr, 0, 0);
	label = lv_label_create(scr);
	lv_obj_set_width(label, UI_SCREEN_W);
	for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++)
		check_font(fonts[i].name, fonts[i].font, fonts[i].size);
	printf("%s ui_noblend %s\n", failures ? "FAIL" : "PASS", UI_DENSITY);
	return failures ? 1 : 0;
}
