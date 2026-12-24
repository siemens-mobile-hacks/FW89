/* SPDX-License-Identifier: MIT */
/*
 * Colour schemes without the UI (ui/theme/scheme.c): the built-in ones, and .7cscheme files, whose
 * format is 7cmOS's (doc/ui/themes.md). A palette is an array of UI_C_COUNT colours, 0xAARRGGBB.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/system/theme.h>

#include "ui_tokens.h"

#define UI_SCHEME_FILE_MAX 65536

/* The built-in schemes: 0 is FW89's own look. */
unsigned ui_scheme_builtins(void);
const char *ui_scheme_builtin_id(unsigned index);
/* A string's key when it has a dot in it. */
const char *ui_scheme_builtin_name(unsigned index);
int ui_scheme_builtin_find(const char *id);
/* Whether the scheme is one of a few base colours: secondary text on its focus bar is drawn paler,
   and nothing behind its status bar. */
bool ui_scheme_plain(unsigned index);
void ui_scheme_builtin_palette(unsigned index, bool light, uint32_t *palette);

/* The colour of a token, or -ENOENT. */
int ui_scheme_token(const char *name);

struct ui_scheme {
	struct fw89_theme_info info;
	uint32_t palette[2][UI_C_COUNT]; /* dark and light, those in info.modes */
};

/* Reads a scheme from the size bytes of json, which it changes: 0, -EBADMSG (not JSON, or not a
   scheme's structure), -EPROTONOSUPPORT, -EINVAL (a bad value) or -ENOMEM. */
int ui_scheme_parse(char *json, size_t size, struct ui_scheme *out);
