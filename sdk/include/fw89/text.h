/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/app.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_STRUCT_V_TRANSLATION 1
struct fw89_translation {
	const char *key;  /* what the app gives to fw89_app_translate(); can be the English text */
	const char *text; /* in the language of this table */
};

/* Registers one borrowed static UTF-8 table for this app and language until destroy. Duplicate
 * language or keys return -EEXIST. No partial registration. */
int fw89_app_add_translations(fw89_app *app, const char *language_code,
        const struct fw89_translation *translations, unsigned count);

/* Looks in this app’s current language table, then in FW89, then returns key. Borrowed result. Use
 * NULL for firmware texts only. */
const char *fw89_app_translate(fw89_app *app, const char *key);

/* Selects the localized plural form and substitutes {n}. App keys may include .one, .few, .many and
 * .other. Fallback uses the base key. */
int fw89_app_translate_plural(
        fw89_app *app, const char *key, long count, char *buffer, size_t size);

/* Formats a byte count for display, such as "7.3 MB". */
int fw89_format_file_size(uint64_t bytes, char *buffer, size_t size);

int fw89_format_path(const char *path, char *buffer, size_t size);

#ifdef __cplusplus
}
#endif
