/* SPDX-License-Identifier: MIT */
#include <stdatomic.h>
#include <stdio.h>

#include <fw89/emoji.h>
#include <fw89/system/store.h>

#include "ui/cjk_font.h"
#include "ui/core.h"
#include "ui/emoji_font.h"

#define REGULAR (!UI_DENSITY_COMPACT)
#define PX      (REGULAR ? 16 : 12)
#define DESCENT (REGULAR ? 4 : 2) /* fills a caption's line, centred in a body's */
#define SPACING 1

static const char *const names[] = {"fw89_emoji"};
static void *addrs[1];
static const struct fw89_emoji_font *_Atomic font;

static void changed(bool open) {
	const struct fw89_emoji_font *f = open ? addrs[0] : NULL;
	if (f && f->version != FW89_STRUCT_V_EMOJI_FONT)
		f = NULL;
	atomic_store(&font, f);
	ui_cjk_changed(open);
	printf("ui: emoji %s\n", f ? "open" : "closed");
}

static const struct fw89_store_pin pin = {
        .library = "emoji", .names = names, .count = 1, .addrs = addrs, .changed = changed};

void ui_emoji_start(void) {
	fw89_store_pin(&pin);
}

bool ui_emoji_ready(void) {
	return atomic_load(&font) != NULL;
}

/* What only changes or joins the emoji before it: the joiner, variation selectors, the keycap,
   skin tones and tags. */
static bool invisible(uint32_t c) {
	return c == 0x200D || c == 0xFE0E || c == 0xFE0F || c == 0x20E3 ||
	       (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F);
}

static bool glyph_dsc(const lv_font_t *lf, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
	(void)lf;
	(void)next;
	const struct fw89_emoji_font *f = atomic_load(&font);
	if (invisible(c)) {
		dsc->adv_w = dsc->box_w = dsc->box_h = 0;
		dsc->ofs_x = dsc->ofs_y = 0;
		dsc->format = LV_FONT_GLYPH_FORMAT_NONE;
		return true;
	}
	if (!f)
		return false;
	uint32_t lo = 0, hi = f->count;
	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		if (f->codepoints[mid] < c)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo == f->count || f->codepoints[lo] != c)
		return false;
	dsc->adv_w = PX + 2 * SPACING;
	dsc->box_w = dsc->box_h = PX;
	dsc->ofs_x = SPACING;
	dsc->ofs_y = -DESCENT;
	dsc->format = LV_FONT_GLYPH_FORMAT_IMAGE;
	dsc->gid.index = lo;
	return true;
}

/* LVGL draws a glyph before it asks for the next, so one unpacked glyph is enough. */
static const void *glyph_bitmap(lv_font_glyph_dsc_t *dsc, lv_draw_buf_t *buf) {
	(void)buf;
	static uint16_t pixels[PX * PX * 3 / 2]; /* the colours, then the alphas */
	static const lv_image_dsc_t image = {
	        .header = {.magic = LV_IMAGE_HEADER_MAGIC,
	                .cf = LV_COLOR_FORMAT_RGB565A8,
	                .w = PX,
	                .h = PX,
	                .stride = PX * 2},
	        .data_size = sizeof(pixels),
	        .data = (const uint8_t *)pixels,
	};
	const struct fw89_emoji_font *f = atomic_load(&font);
	if (!f || dsc->gid.index >= f->count)
		return NULL;
	const uint8_t *g = f->glyphs[REGULAR ? FW89_EMOJI_REGULAR : FW89_EMOJI_COMPACT] +
	                   dsc->gid.index * FW89_EMOJI_GLYPH_BYTES(PX);
	const uint8_t *alphas = g + 32, *indexes = g + 48;
	uint8_t *alpha = (uint8_t *)(pixels + PX * PX);
	for (unsigned i = 0; i < PX * PX; i++) {
		unsigned k = i & 1 ? indexes[i / 2] & 15 : indexes[i / 2] >> 4;
		pixels[i] = (uint16_t)(g[2 * k] | g[2 * k + 1] << 8);
		alpha[i] = alphas[k];
	}
	return &image;
}

const lv_font_t ui_font_emoji = {
        .get_glyph_dsc = glyph_dsc,
        .get_glyph_bitmap = glyph_bitmap,
        .line_height = PX,
        .base_line = DESCENT,
        .subpx = LV_FONT_SUBPX_NONE,
};
