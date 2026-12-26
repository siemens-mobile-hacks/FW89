/* SPDX-License-Identifier: MIT */
/*
 * The word being typed with T9, with the stock's key results (doc/ui/stock-t9.md) and without any
 * drawing. The word is always the w->shown characters before the cursor of its struct mt. After
 * the last candidate comes one blank: underscores, which leaving the word removes.
 */
#pragma once

#include "ui/multitap.h"
#include "ui/t9.h"

struct t9_word {
	struct t9_choices c;
	char keys[T9_LENGTH + 1];       /* 2-9, and at most one 0 for a mark inside the word */
	char base[T9_BYTES];            /* the word before that mark, in small letters */
	uint32_t capitals;              /* one bit per character */
	uint32_t mark_until;            /* until when another 0 means the punctuation cycle */
	unsigned shown, choice, before; /* before: the choice a held digit goes back to */
	bool open, added;               /* added: the last digit press extended the word */
	bool learn;                     /* closed words go to the history */
};

/* A press of 0 or 2-9 in T9 mode. */
void t9w_digit(struct t9_word *w, struct mt *m, int digit, uint32_t now_ms, uint32_t commit_ms);
/* The same key held: the word without that press ends, and the digit follows it. */
void t9w_hold_digit(struct t9_word *w, struct mt *m, int digit);
void t9w_next(struct t9_word *w, struct mt *m);
/* No candidate is shown: the right softkey spells the word. */
bool t9w_blank(const struct t9_word *w);
/* Back to the first candidate, without the key that had none: what Spell starts from. */
void t9w_unblank(struct t9_word *w, struct mt *m);
/* Takes the last key back; false when no word is open. */
bool t9w_clear(struct t9_word *w, struct mt *m);
/* Ends the word where it is; learn: it was typed on purpose. */
void t9w_close(struct t9_word *w, struct mt *m, bool learn);
/* What is before character at of the text, as t9_next takes it: the word in small letters if only
 * blanks part it from there, or "." "," "*". It comes from the text alone, however that was
 * written. */
void t9w_before(const struct mt *m, unsigned at, char before[T9_BYTES]);
/* Forgets the word after something else changed the text. */
void t9w_forget(struct t9_word *w);
/* Left and Right: out of an open word, into a known one at the cursor, or one character. */
void t9w_left(struct t9_word *w, struct mt *m);
void t9w_right(struct t9_word *w, struct mt *m);
