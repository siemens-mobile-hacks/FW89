/* SPDX-License-Identifier: MIT */
/*
 * Multi-tap text entry, without any drawing (doc/ui/README.md, "Multi-tap editor"; D20). The
 * editor widget (ui/widgets/editor.c) draws this state; host tests drive it directly.
 *
 * Text is UTF-8. Positions and lengths are in characters, not bytes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MT_TEXT_MAX 1024 /* bytes, terminator included */

enum mt_mode { MT_SENTENCE, MT_LOWER, MT_UPPER, MT_DIGITS, MT_MODE_COUNT };
enum mt_lang { MT_EN, MT_RU, MT_LANG_COUNT };

struct mt {
	char text[MT_TEXT_MAX];
	unsigned len;  /* characters */
	unsigned cur;  /* cursor, in characters */
	unsigned max;  /* most characters allowed */
	uint8_t mode;  /* enum mt_mode */
	uint8_t lang;  /* enum mt_lang */
	bool fat;      /* refuse \ / : * ? " < > | */
	int8_t pend;   /* digit whose letter is still being chosen (the one before the cursor), or -1 */
	uint8_t idx;   /* its position in the key's letters */
	bool up;       /* the pending letter is upper case */
	uint32_t until; /* ms when the pending letter commits */
};

void mt_init(struct mt *m, const char *text, enum mt_lang lang, unsigned max, bool fat);
/* A digit key at time now_ms (multitap commit after commit_ms). Returns true if the text changed. */
bool mt_digit(struct mt *m, int digit, uint32_t now_ms, uint32_t commit_ms);
/* Commits a pending letter when its time is up; true if it did. */
bool mt_tick(struct mt *m, uint32_t now_ms);
void mt_commit(struct mt *m);
/* # (next mode), hold # (other alphabet, back to sentence case). */
void mt_next_mode(struct mt *m);
void mt_next_lang(struct mt *m);
/* Inserts a string (from the symbol table) at the cursor; false if refused (FAT, length). */
bool mt_insert(struct mt *m, const char *s);
/* Right softkey: erases the character before the cursor. False if nothing was erased. */
bool mt_erase(struct mt *m);
void mt_left(struct mt *m);
void mt_right(struct mt *m);
void mt_home(struct mt *m);
void mt_end(struct mt *m);

/* The letters of a digit key in the current alphabet ("abc2äàáâåæç"), case as they would be
   entered. */
const char *mt_letters(const struct mt *m, int digit);
/* The upper case of a letter of the key tables. */
uint32_t mt_upper(uint32_t c);
/* Byte offset of character n in the text. */
size_t mt_offset(const struct mt *m, unsigned n);
/* The mode label for the header pill: "Abc", "abc", "ABC", "123", or "Абв", "абв", "АБВ". */
const char *mt_mode_label(const struct mt *m);
/* The symbol table (doc/ui/README.md), as UTF-8 strings. */
extern const char *const mt_symbols[];
extern const unsigned mt_symbol_count;
