/* SPDX-License-Identifier: MIT */
/*
 * The colour schemes (doc/ui/themes.md): the built-in ones and those installed from .7cscheme
 * files, each with a dark or a light variant or both. The calls and the tokens are 7cmOS's. Most
 * apps need none of this: the colours of fw89/ui.h and fw89_theme_color() are the scheme's. (SDK 0.72)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_color {
	FW89_COLOR_TEXT,
	FW89_COLOR_TEXT_SECONDARY, /* secondary */
	FW89_COLOR_TEXT_HINT, /* hints */
	FW89_COLOR_ACCENT,
	FW89_COLOR_TEXT_ON_ACCENT,
	FW89_COLOR_SUCCESS,
	FW89_COLOR_WARNING,
	FW89_COLOR_DANGER,
	FW89_COLOR_BACKGROUND,
	FW89_COLOR_SURFACE, /* cards, the idle widget */
	FW89_COLOR_RAISED_SURFACE,
	FW89_COLOR_DIVIDER,
	FW89_COLOR_COUNT,
};

enum fw89_gap {
	FW89_GAP_0,
	FW89_GAP_XS,
	FW89_GAP_S,
	FW89_GAP_M,
	FW89_GAP_L,
	FW89_GAP_XL
};

enum fw89_size {
	FW89_SIZE_STATUS_BAR_HEIGHT, /* 0 on square screens */
	FW89_SIZE_TITLE_HEIGHT,
	FW89_SIZE_SOFTKEY_BAR_HEIGHT,
	FW89_SIZE_SIDE_PADDING,
	FW89_SIZE_COVER_THUMBNAIL, /* in lists */
	FW89_SIZE_COVER_WIDGET,    /* on the idle screen */
	FW89_SIZE_COVER_PLAYER,    /* in Music */
	FW89_SIZE_ICON_LARGE,
	FW89_SIZE_ICON_SMALL,
	FW89_SIZE_ROW_IMAGE, /* in a row with one line */
	FW89_SIZE_COUNT,
	FW89_SIZE_SCREEN_W, /* firmware compatibility. Use fw89_display_width(). */
	FW89_SIZE_SCREEN_H
};

/* Pixels on the active panel. FW89_SIZE_STATUS_BAR_HEIGHT is the space reserved in apps (0 on
   square panels). */
int fw89_theme_size(enum fw89_size size);
int fw89_theme_gap(enum fw89_gap gap);

#ifdef __cplusplus
}
#endif
