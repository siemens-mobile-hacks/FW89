/* SPDX-License-Identifier: MIT */
/* ui/port/text_ap.c: the same lengths and text as LVGL's shaping, for any bytes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"

size_t lv_text_ap_strlen_lvgl(const char *txt);
void lv_text_ap_proc_lvgl(const char *txt, char *txt_out);
size_t lv_text_ap_strlen(const char *txt);
void lv_text_ap_proc(const char *txt, char *txt_out);

/* lv_conf.h's default font, which nothing here draws with. */
const lv_font_t ui_font_body;

void ui_assert_failed(void) {
	printf("FAIL LVGL assert\n");
	abort();
}

static int failures;

static void check(const char *txt) {
	size_t want = lv_text_ap_strlen_lvgl(txt), got = lv_text_ap_strlen(txt);
	if (got != want) {
		printf("FAIL length of \"%s\": %zu, LVGL %zu\n", txt, got, want);
		failures++;
		return;
	}
	char *a = calloc(1, want + 1), *b = calloc(1, want + 1), *c = calloc(1, strlen(txt) + want + 1);
	lv_text_ap_proc_lvgl(txt, a);
	lv_text_ap_proc(txt, b);
	strcpy(c, txt);
	lv_text_ap_proc(c, c);
	if (strcmp(a, b) || strcmp(a, c)) {
		printf("FAIL text of \"%s\" differs from LVGL's\n", txt);
		failures++;
	}
	free(a);
	free(b);
	free(c);
}

int main(void) {
	lv_init();
	static const char *const fixed[] = {"", "Settings", "Настройки", "שלום", "مرحبا", "سلام دنیا",
	        "ﻻ", "file \xF0\x9F\x98\x80.txt", "\xF0\x9F\xBA\x81",
	        "\xEF\xBB\xBF"
	        "bom",
	        "caf\xC3\xA9", "\xC0\xAF", "\xE0\x80\xAF", "\xE2\x82", "\xD8", "\x80", "日本語", "ـ",
	        "۱۲۳"};
	for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
		check(fixed[i]);
	/* Random strings over bytes that start, continue, break and alias the ranges. */
	static const unsigned char bytes[] = {'a', ' ', 0x80, 0x81, 0x9F, 0xA0, 0xA2, 0xA7, 0xAD, 0xB5,
	        0xBB, 0xBF, 0xC0, 0xC2, 0xD0, 0xD7, 0xD8, 0xD9, 0xDB, 0xDC, 0xDF, 0xE0, 0xE2, 0xED,
	        0xEE, 0xEF, 0xF0, 0xF4, 0xF8, 0xFF};
	srand(89);
	char txt[16];
	for (int n = 0; n < 200000; n++) {
		size_t len = (size_t)(rand() % 8);
		for (size_t i = 0; i < len; i++)
			txt[i] = (char)bytes[rand() % (int)sizeof(bytes)];
		txt[len] = 0;
		check(txt);
	}
	if (failures)
		return 1;
	printf("PASS text_ap\n");
	return 0;
}
