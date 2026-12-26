/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

/* t9en_v2 and t9ru_v2. All pointers refer to read-only package data. Change
 * the export names if the layout or bitstream changes. */
struct t9_index {
	/* A digit bucket's bit offset is base[bucket / 4] + start[bucket], with a final sentinel. */
	const uint32_t *base;
	const uint16_t *start;
	const uint8_t *bits;
};

/* The words of the pairs, sorted by their codes: letters as in the alphabet, then "'.,*" and a mark
 * before a capital. A word is stored as 4 bits letters shared with the word before it, 5 bits of
 * further codes and those; then 3 bits of what may follow it and that many numbers of words: 0 and
 * 6 bits into common, or 1 and 12 bits. Each T9_BLOCK words start afresh. */
#define T9_BLOCK 32
struct t9_pairs {
	const uint32_t *start; /* the blocks' bit offsets */
	const uint16_t *common;
	const uint8_t *bits;
	uint16_t words;
};

struct t9_dictionary {
	struct t9_index words, forms;
	const uint16_t *offsets;
	const uint8_t *endings;
	struct t9_pairs pairs; /* the words "." "," "*": see t9_next */
	uint16_t alphabet[33]; /* Unicode in keypad order */
	char digits[34];
	uint8_t base[8], width[8]; /* first alphabet index and bits per key */
};
