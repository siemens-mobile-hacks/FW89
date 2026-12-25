/* SPDX-License-Identifier: MIT */
/* ui/port/patches/0001-lv_text-long-words.patch: the lines break where LVGL's own code breaks them,
   and a word of any length takes a time that grows with it, not with its square. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "font/lv_font_private.h"
#include "misc/lv_text_ap.h"
#include "misc/lv_text_private.h"

/* LVGL's own file, its functions as up_*. */
__typeof__(lv_text_encoded_letter_next_2) up_lv_text_encoded_letter_next_2;
__typeof__(lv_text_get_line_width) up_lv_text_get_line_width;
__typeof__(lv_text_get_next_line) up_lv_text_get_next_line;
__typeof__(lv_text_get_size_attributes) up_lv_text_get_size_attributes;
__typeof__(lv_text_get_size_internal) up_lv_text_get_size_internal;
__typeof__(lv_text_get_width) up_lv_text_get_width;
#define lv_font_get_bottom_trim up_lv_font_get_bottom_trim
#define lv_font_get_top_trim up_lv_font_get_top_trim
#define lv_text_attributes_init up_lv_text_attributes_init
#define lv_text_cut up_lv_text_cut
#define lv_text_encoded_conv_wc up_lv_text_encoded_conv_wc
#define lv_text_encoded_get_byte_id up_lv_text_encoded_get_byte_id
#define lv_text_encoded_get_char_id up_lv_text_encoded_get_char_id
#define lv_text_encoded_letter_next_2 up_lv_text_encoded_letter_next_2
#define lv_text_encoded_next up_lv_text_encoded_next
#define lv_text_encoded_prev up_lv_text_encoded_prev
#define lv_text_encoded_size up_lv_text_encoded_size
#define lv_text_get_encoded_length up_lv_text_get_encoded_length
#define lv_text_get_line_width up_lv_text_get_line_width
#define lv_text_get_next_line up_lv_text_get_next_line
#define lv_text_get_size up_lv_text_get_size
#define lv_text_get_size_attributes up_lv_text_get_size_attributes
#define lv_text_get_size_internal up_lv_text_get_size_internal
#define lv_text_get_width up_lv_text_get_width
#define lv_text_ins up_lv_text_ins
#define lv_text_is_cmd up_lv_text_is_cmd
#define lv_text_set_text_vfmt up_lv_text_set_text_vfmt
#define lv_text_unicode_to_encoded up_lv_text_unicode_to_encoded
#include "misc/lv_text.c"
#undef lv_font_get_bottom_trim
#undef lv_font_get_top_trim
#undef lv_text_attributes_init
#undef lv_text_cut
#undef lv_text_encoded_conv_wc
#undef lv_text_encoded_get_byte_id
#undef lv_text_encoded_get_char_id
#undef lv_text_encoded_letter_next_2
#undef lv_text_encoded_next
#undef lv_text_encoded_prev
#undef lv_text_encoded_size
#undef lv_text_get_encoded_length
#undef lv_text_get_line_width
#undef lv_text_get_next_line
#undef lv_text_get_size
#undef lv_text_get_size_attributes
#undef lv_text_get_size_internal
#undef lv_text_get_width
#undef lv_text_ins
#undef lv_text_is_cmd
#undef lv_text_set_text_vfmt
#undef lv_text_unicode_to_encoded

const lv_font_t ui_font_body;

void ui_assert_failed(void) {
	abort();
}

static unsigned long measured;

static bool glyph(const lv_font_t *font, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next) {
	(void)font, (void)next;
	measured++;
	memset(d, 0, sizeof(*d));
	d->adv_w = letter < ' ' ? 0 : 4 + letter % 7;
	return true;
}

int main(void) {
	static const char *const parts[] = {"a", "W", "mi", "ж", "Щ", " ", "  ", "-", ",", ".", "\n",
	        "\r\n", "中", "http://", "0123456789", "abcdefghijklmnop"};
	static char text[20001];
	const lv_font_t font = {.get_glyph_dsc = glyph, .line_height = 10};
	int failed = 0;
	srand(89);
	for (int round = 0; round < 20000 && !failed; round++) {
		size_t n = 0;
		/* Few or no spaces in some rounds, many in others. */
		int long_words = rand() % 3;
		for (int k = rand() % 40; k >= 0; k--) {
			const char *p = parts[(size_t)rand() % (sizeof(parts) / sizeof(parts[0]))];
			if (long_words && strchr(" -,\n\r", p[0]) && rand() % 4)
				continue;
			n += (size_t)snprintf(text + n, sizeof(text) - n, "%s", p);
		}
		lv_text_attributes_t a = {.max_width = 10 + rand() % 200, .letter_space = rand() % 3};
		for (const char *at = text; *at;) {
			lv_text_attributes_t b = a, c = a;
			int32_t wa, wb;
			uint32_t mine = lv_text_get_next_line(at, UINT32_MAX, &font, &wa, &b);
			uint32_t own = up_lv_text_get_next_line(at, UINT32_MAX, &font, &wb, &c);
			if (mine != own || !mine) {
				printf("FAIL width %d: \"%s\" breaks at %u, LVGL's at %u\n", (int)a.max_width, at,
				        (unsigned)mine, (unsigned)own);
				failed = 1;
				break;
			}
			at += mine;
		}
	}
	memset(text, 'x', sizeof(text) - 1);
	text[sizeof(text) - 1] = 0;
	lv_point_t size;
	measured = 0;
	lv_text_get_size(&size, text, &font, 0, 0, 200, LV_TEXT_FLAG_NONE);
	printf("one word of %zu letters: %lu measured\n", strlen(text), measured);
	if (measured > 10 * strlen(text))
		failed = 1;
	puts(failed ? "FAIL test_long_word" : "ok test_long_word");
	return failed;
}
