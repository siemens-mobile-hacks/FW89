/* SPDX-License-Identifier: MIT */
/*
 * The colour schemes (doc/ui/themes.md): the built-in ones and those installed from .7cscheme
 * files, each with a dark or a light variant or both. The calls and the tokens are 7cmOS's. Most
 * apps need none of this: the colours of fw89/ui.h and fw89_rgb565() are the scheme's. (SDK 0.72)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The schemes in display order; an index past the end gives NULL. */
unsigned fw89_theme_scheme_count(void);
const char *fw89_theme_scheme_id(unsigned index);
const char *fw89_theme_scheme_name(unsigned index);
/* The scheme in use, and whether it is its light variant (light may be NULL). */
unsigned fw89_theme_selected(bool *light);
/* Shows a variant and keeps the choice: 0, -ENOENT without such a scheme or variant, or the error
   of reading or saving it. Every screen is built again. */
int fw89_theme_apply(unsigned index, bool light);
/* A semantic colour of the scheme in use ("list.selection.background") as 0xAARRGGBB: 0, or
   -ENOENT for an unknown token. */
int fw89_theme_lookup(const char *token, uint32_t *argb);
