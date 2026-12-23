/* SPDX-License-Identifier: MIT */
/*
 * Emoji in the UI's text (fw89/emoji.h): the last fallback of the fonts that fall back to CJK
 * (tools/fonts/cjk_proxy.py). Its glyphs are those of the "emoji" library while the store keeps it
 * open; without it emoji show LVGL's placeholder boxes.
 */
#pragma once

#include <stdbool.h>

#include "lvgl.h"

extern const lv_font_t ui_font_emoji;

/* From the UI thread at its start: asks the store to keep the library open. */
void ui_emoji_start(void);
/* Whether there are glyphs now. */
bool ui_emoji_ready(void);
