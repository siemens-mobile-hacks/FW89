/* SPDX-License-Identifier: MIT */
/*
 * The emoji library (SDK 0.68): colour glyphs for all text of the UI. The firmware has none of its
 * own and draws boxes; while a library (fw89/package.h) named "emoji" is installed that exports
 * a struct fw89_emoji_font as fw89_emoji, its glyphs are drawn from there, straight from the apps
 * area. An app that shows emoji puts such a library into its package and requires it
 * (FW89_REQUIRES("emoji", "1.0")).
 *
 * A glyph is one code point. Sequences show as the glyphs of their parts: the joiners, variation
 * selectors and skin tones take no space.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


/* A glyph of px x px pixels (px even): 16 colours, RGB565 little-endian; 16 alphas, 0-255; then a
   4-bit index into both for each pixel, by rows, the left one of a pair in the high bits. */
#define FW89_EMOJI_GLYPH_BYTES(px) (16 * 2 + 16 + (px) * (px) / 2)

enum {
	FW89_EMOJI_COMPACT, /* 12 px, for the 132x176 screens */
	FW89_EMOJI_REGULAR, /* 16 px, for the 240x320 ones */
	FW89_EMOJI_SIZE_COUNT
};

#define FW89_STRUCT_V_EMOJI_FONT 1
struct fw89_emoji_font {
	uint32_t version;           /* FW89_STRUCT_V_EMOJI_FONT */
	uint32_t count;             /* glyphs */
	const uint32_t *codepoints; /* of each glyph, ascending */
	const uint8_t *glyphs[FW89_EMOJI_SIZE_COUNT]; /* count glyphs of each size, in that order */
};

#ifdef __cplusplus
}
#endif
