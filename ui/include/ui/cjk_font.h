/* SPDX-License-Identifier: MIT */
/*
 * The CJK fallback fonts when their glyphs are the cjkfont package's (D131): the image has
 * ui_font_cjk_<n> (tools/fonts/cjk_proxy.py) with only the arrows of its own, and while the store
 * keeps the package open (fw89_store_pin) its glyphs come from there. Without it (not installed,
 * not yet relinked, or the store writing) CJK text shows LVGL's placeholder boxes.
 */
#pragma once

#include <stdbool.h>

#include "lvgl.h"

struct ui_cjk_font {
	const char *name;       /* the package's export of the same name */
	const lv_font_t *base;  /* the image's part: the arrows */
	const lv_font_t *_Atomic real; /* the package's, while open */
};

/* NULL-terminated, generated with the fonts. */
extern struct ui_cjk_font *const ui_cjk_fonts[];

bool ui_cjk_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
        uint32_t next);
const void *ui_cjk_glyph_bitmap(lv_font_glyph_dsc_t *dsc, lv_draw_buf_t *buf);

/* From the UI thread at its start: asks the store to keep the package open. */
void ui_cjk_start(void);
/* The UI thread around its work (LVGL's timers and refresh): the store waits for the end of it
   before it writes. */
void ui_cjk_busy(bool busy);
/* For a font whose glyphs the store opened or is about to close, from its pin's changed(), the
   glyphs taken away first: waits for the UI to be done with them, and measures all text again. */
void ui_cjk_changed(bool open);
/* "font", "boxes" or "none" (an image with the CJK glyphs of its own). */
const char *ui_cjk_state(void);
