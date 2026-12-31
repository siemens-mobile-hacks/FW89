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

enum mt_mode {
	MT_ONCE, /* a capital for the next letter, then small ones */
	MT_LOWER,
	MT_UPPER, /* capitals until the mode is changed */
	MT_DIGITS,
	MT_MODE_COUNT
};
enum mt_lang { MT_EN, MT_RU, MT_LANG_COUNT };

struct mt {
	char text[MT_TEXT_MAX];
	unsigned len;  /* characters */
	unsigned cur;  /* cursor, in characters */
	unsigned max;  /* most characters allowed */
	uint8_t mode;  /* enum mt_mode */
	uint8_t lang;  /* enum mt_lang */
	bool fat;      /* refuse \ / : * ? " < > | */
	bool phone;    /* a phone number: refuse all but digits, + * # */
	bool code;     /* with phone: digits only */
	bool tones;    /* with phone: pauses too, and the tones after them */
	bool multiline; /* takes a newline */
	bool autocase;  /* a sentence starts with a capital */
	bool names;     /* every word does: a person's name */
	bool manual;    /* MT_ONCE was asked for: a space or a cursor move keeps it */
	bool t9;        /* the chosen method is T9; the editor does the prediction */
	bool cycling;   /* the last key was #: see mt_next_mode */
	bool other;     /* this run of # has reached its second method */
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
/* A held digit key: the digit itself in place of the letter being chosen. */
void mt_hold_digit(struct mt *m, int digit);
/* A held 0 in a phone number, in place of the 0 just typed: "+" at the start, further on a pause
   if the field takes tones. */
void mt_hold_zero(struct mt *m);
/* # as the stock steps (doc/ui/stock-t9.md, "The # key"): abc, Abc, then the same in the other
   method, 123, abc... Straight after a capital, abc goes to ABC. The caller clears m->cycling on
   any other key. */
void mt_next_mode(struct mt *m, bool t9_available);
void mt_set_mode(struct mt *m, enum mt_mode mode);
void mt_set_lang(struct mt *m, enum mt_lang lang);
/* The case after a change of the text: Abc at the start of a sentence, else abc. keep: the change
   had no letter, so a capital that was asked for still waits. */
void mt_recase(struct mt *m, bool keep);
/* Inserts a string (from the symbol table) at the cursor; false if refused (FAT, length). */
bool mt_insert(struct mt *m, const char *s);
/* Replace previous characters with a candidate; bit n of capitals is for its character n. */
bool mt_replace_word(struct mt *m, unsigned previous, const char *word, uint32_t capitals);
/* Right softkey: erases the character before the cursor. False if nothing was erased. */
bool mt_erase(struct mt *m);
void mt_left(struct mt *m);
void mt_right(struct mt *m);
/* Held Left, Right and Clear: by words. */
void mt_word_left(struct mt *m);
void mt_word_right(struct mt *m);
bool mt_erase_word(struct mt *m);
void mt_home(struct mt *m);
void mt_end(struct mt *m);

/* The letters of a digit key in the current alphabet ("abc2äàáâåæç"), case as they would be
   entered. */
const char *mt_letters(const struct mt *m, int digit);
/* The upper case of a letter of the key tables. */
uint32_t mt_upper(uint32_t c);
bool mt_is_upper(uint32_t c);
/* A space or a line's end. */
bool mt_blank(uint32_t c);
/* A letter or a digit. */
bool mt_wordy(uint32_t c);
/* The digit key (2-9) with this letter in the alphabet's own part of its cycle, or -1. */
int mt_key(enum mt_lang lang, uint32_t c);
/* Character n of the text; 0 past its end. */
uint32_t mt_char(const struct mt *m, unsigned n);
/* Byte offset of character n in the text. */
size_t mt_offset(const struct mt *m, unsigned n);
/* The mode label for the header pill: "Abc", "abc", "ABC", "123", or "Абв", "абв", "АБВ". */
const char *mt_mode_label(const struct mt *m);
/* The alphabet's short name for the editor's line and hints: "EN" or "RU". */
const char *mt_lang_label(enum mt_lang lang);
/* The symbol table (doc/ui/README.md), as UTF-8 strings, laid out as the stock of each screen
   size does, so the same keys reach the same symbol. */
struct mt_symbol_table {
	const char *const *sym;
	uint8_t count, cols, first; /* first: where the cursor starts; "" fills up a row */
};
extern const struct mt_symbol_table mt_symbols_240, mt_symbols_132;
/* False for what the field refuses: FAT's forbidden characters, a newline in a single line. */
bool mt_symbol_allowed(const struct mt *m, const char *sym);

/* Puts a space at character at, before the cursor, or takes the one there away. A letter that is
   still being chosen and the case stay as they are. */
bool mt_space_at(struct mt *m, unsigned at, bool on);

/* Replace a prose selection atomically. text is external UTF-8. */
bool mt_replace_range(struct mt *m, unsigned first, unsigned last, const char *text);
