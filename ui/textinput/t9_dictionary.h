/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

/* t9en_v1 and t9ru_v1. All pointers refer to read-only package data. Change
 * the export names if the layout or bitstream changes. */
struct t9_index {
	const uint32_t *start; /* bit offsets by digit bucket, with a final sentinel */
	const uint8_t *bits;
};

struct t9_dictionary {
	struct t9_index words, forms;
	const uint16_t *offsets;
	const uint8_t *endings;
	/* "word\0next\0next\0\0"..., an empty word at the end. The words "." "," "*": see t9_next. */
	const char *phrases;
	uint16_t alphabet[33]; /* Unicode in keypad order */
	char digits[34];
	uint8_t base[8], width[8]; /* first alphabet index and bits per key */
};
