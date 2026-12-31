/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/app.h>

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
