/* SPDX-License-Identifier: MIT */
/*
 * LVGL's Arabic and Persian shaping (lv_text_ap.c) looks every character of every label up in its
 * table, twice. ui/ui.cmake renames its two entry points to *_lvgl; these call them only for text
 * they could change. They can't change well-formed UTF-8 with no character in U+0600..U+06FF or
 * U+F000..U+FFFF and no 4-byte one (LVGL looks characters up as 16 bits): it would come back the
 * same, and its length is strlen.
 */
#include <stdbool.h>
#include <string.h>

#include "lvgl.h"

size_t lv_text_ap_strlen_lvgl(const char *txt);
void lv_text_ap_proc_lvgl(const char *txt, char *txt_out);
size_t lv_text_ap_strlen(const char *txt);
void lv_text_ap_proc(const char *txt, char *txt_out);

static bool cont(unsigned char c) {
	return (c & 0xC0) == 0x80;
}

/* The text's length if shaping leaves it as it is, or -1. */
static long plain(const char *txt) {
	const unsigned char *p = (const unsigned char *)txt, *start = p;
	while (*p) {
		unsigned char c = *p;
		if (c < 0x80) {
			p++;
		} else if (c >= 0xC2 && c <= 0xDF && (c < 0xD8 || c > 0xDB)) {
			if (!cont(p[1]))
				return -1;
			p += 2;
		} else if (c >= 0xE0 && c <= 0xEE) {
			if (!cont(p[1]) || !cont(p[2]) || (c == 0xE0 && p[1] < 0xA0))
				return -1;
			p += 3;
		} else {
			return -1;
		}
	}
	return (long)(p - start);
}

size_t lv_text_ap_strlen(const char *txt) {
	long n = txt ? plain(txt) : -1;
	return n >= 0 ? (size_t)n : lv_text_ap_strlen_lvgl(txt);
}

void lv_text_ap_proc(const char *txt, char *txt_out) {
	long n = txt && txt_out ? plain(txt) : -1;
	if (n < 0) {
		lv_text_ap_proc_lvgl(txt, txt_out);
		return;
	}
	if (txt_out != txt)
		memmove(txt_out, txt, (size_t)n + 1);
}
