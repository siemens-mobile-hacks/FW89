/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/app.h>

/* Firmware-only row tail. Keep the app icon on the left and show the update
 * arrow on the right, before the optional version. */
#define FW89_TAIL_UPDATE 0x80

struct fw89_thumbnail {
	unsigned w, h;
	uint16_t pixels[];
};

/* After fw89_textview. Pictures and their array stay with the app until the next build. */
struct fw89_gallery {
	const struct fw89_thumbnail *pictures[8];
	unsigned count, selected;
};
void fw89_textview_gallery(fw89_screen *s, const struct fw89_gallery *gallery, bool reveal);
void fw89_title_tabs(fw89_screen *s, const char *left, const char *right, bool second);

/* Single-line editor over the Store's current list or empty state. */
struct fw89_editor_definition;
void fw89_market_search(fw89_app *app, const struct fw89_editor_definition *def);
