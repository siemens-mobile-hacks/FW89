/* SPDX-License-Identifier: MIT */
/* ui/theme/marquee.c: a scrolling text drawn from its strip looks at every step like the one LVGL
 * draws letter by letter. Both scroll in step, one under the other. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/marquee.h"
#include "ui_fonts.h"

#define W    100
#define STEP 33

static uint16_t screen[2 * 64][W];
static uint32_t now;
static unsigned strips;
static int failures;

#define CHECK(c)                                                    \
	do {                                                            \
		if (!(c)) {                                                 \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                             \
		}                                                           \
	} while (0)

void ui_assert_failed(void);
void ui_assert_failed(void) {
	abort();
}

void __real_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at);
void __wrap_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at);
void __wrap_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at) {
	strips++;
	__real_lv_draw_image(l, d, at);
}

static uint32_t tick(void) {
	return now;
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
	int32_t w = lv_area_get_width(a);
	for (int32_t y = a->y1; y <= a->y2; y++, px += w * 2)
		memcpy(&screen[y][a->x1], px, (size_t)w * 2);
	lv_display_flush_ready(d);
}

static lv_obj_t *label(const lv_font_t *font, int32_t y, const char *text) {
	lv_obj_t *l = lv_label_create(lv_screen_active());
	lv_obj_set_pos(l, 0, y);
	lv_obj_set_size(l, W, lv_font_get_line_height(font));
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0xFF6A3D), 0);
	lv_obj_set_style_anim_duration(l, lv_anim_speed(28), 0);
	lv_label_set_text(l, text);
	return l;
}

static void scroll(lv_obj_t *const l[2]) {
	for (unsigned i = 0; i < 2; i++) {
		lv_label_set_long_mode(l[i], LV_LABEL_LONG_MODE_CLIP);
		lv_obj_update_layout(l[i]);
	}
	for (unsigned i = 0; i < 2; i++)
		lv_label_set_long_mode(l[i], LV_LABEL_LONG_MODE_SCROLL);
	ui_marquee(l[0], true);
}

/* Letters that overlap are joined in the strip, not blended twice: a step of rounding. */
static bool near(uint16_t a, uint16_t b) {
	return abs((a >> 11) - (b >> 11)) < 2 && abs((a >> 5 & 63) - (b >> 5 & 63)) < 2 &&
	       abs((a & 31) - (b & 31)) < 2;
}

/* Returns the number of steps that moved the text. */
static unsigned same(const lv_font_t *font, unsigned steps) {
	int32_t h = lv_font_get_line_height(font);
	uint16_t before[64][W];
	unsigned moved = 0, wrong = 0;
	for (unsigned i = 0; i < steps; i++) {
		memcpy(before, screen, sizeof(before));
		now += STEP;
		lv_timer_handler();
		moved += memcmp(before, screen, sizeof(before[0]) * (size_t)h) != 0;
		for (int32_t px = 0; px < h * W; px++)
			wrong += !near(screen[px / W][px % W], screen[h + px / W][px % W]);
	}
	CHECK(!wrong);
	return moved;
}

static void test(const lv_font_t *font) {
	int32_t h = lv_font_get_line_height(font);
	const char *text = "AVAST Tomorrow, a long Title that never fits (Привет)";
	lv_obj_t *l[2] = {label(font, 0, text), label(font, h, text)};
	strips = 0;
	scroll(l);
	/* To the end and back. */
	unsigned moved = same(font, 900);
	CHECK(moved > 100);
	CHECK(strips > 100);

	/* Another text and colour, from its beginning. */
	ui_marquee(l[0], false);
	for (unsigned i = 0; i < 2; i++) {
		lv_label_set_long_mode(l[i], LV_LABEL_LONG_MODE_DOTS);
		lv_label_set_text(l[i], "Something else, as long as the one before it");
		lv_obj_set_style_text_color(l[i], lv_color_white(), 0);
		lv_obj_set_style_text_opa(l[i], LV_OPA_70, 0);
	}
	strips = 0;
	scroll(l);
	CHECK(same(font, 200) > 50);
	CHECK(strips > 50);

	/* A letter that no font has is drawn as a box, by LVGL. */
	ui_marquee(l[0], false);
	for (unsigned i = 0; i < 2; i++) {
		lv_label_set_long_mode(l[i], LV_LABEL_LONG_MODE_DOTS);
		lv_label_set_text(l[i], "A letter without a glyph: \xE1\x8D\x88, in a long text");
	}
	strips = 0;
	scroll(l);
	CHECK(same(font, 200) > 50);
	CHECK(!strips);

	lv_obj_delete(l[0]);
	lv_obj_delete(l[1]);
}

int main(void) {
	static uint8_t buf[W * 2 * 64 * 2];
	lv_init();
	lv_tick_set_cb(tick);
	lv_display_t *d = lv_display_create(W, 2 * 64);
	lv_display_set_flush_cb(d, flush);
	lv_display_set_buffers(d, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x102030), 0);
	lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
	test(UI_FONT_BODY);
	test(UI_FONT_TITLE);
	return failures ? 1 : 0;
}
