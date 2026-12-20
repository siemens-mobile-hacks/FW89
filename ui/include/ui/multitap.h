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
	uint8_t before_digits; /* the case mode (enum mt_mode) that long # returns to from 123 */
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
/* # (the appmgr sends a short press on its release): the letter case, Abc → abc → ABC → Abc;
   from 123, back to the letters. */
void mt_next_mode(struct mt *m);
/* Hold # (sent as the long event alone): 123 and back, to the case mode that was set before. */
void mt_toggle_digits(struct mt *m);
/* Hold *: the other alphabet, back to sentence case. */
void mt_next_lang(struct mt *m);
/* Inserts a string (from the symbol table) at the cursor; false if refused (FAT, length). */
bool mt_insert(struct mt *m, const char *s);
/* Replace previous characters with a normalized English or Russian candidate. */
bool mt_replace_word(struct mt *m, unsigned previous, const char *word);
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
/* The alphabet's short name for the editor's line and hints: "EN" or "RU". */
const char *mt_lang_label(enum mt_lang lang);
/* The symbol table (doc/ui/README.md), as UTF-8 strings. */
extern const char *const mt_symbols[];
extern const unsigned mt_symbol_count;
/* False when the editor is a FAT name and the symbol holds a character FAT forbids. */
bool mt_symbol_allowed(const struct mt *m, const char *sym);

/* Replace a prose selection atomically. text is external UTF-8. */
bool mt_replace_range(struct mt *m, unsigned first, unsigned last, const char *text);
