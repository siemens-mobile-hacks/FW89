/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/system/t9.h>

#define T9_LENGTH  FW89_T9_LENGTH
#define T9_BYTES   FW89_T9_BYTES
#define T9_CHOICES 16
struct t9_choices {
	char word[T9_CHOICES][T9_BYTES];
	unsigned count, exact;
};

void t9_start(void);
bool t9_available(bool ru);
bool t9_normalize(const char *text, char out[T9_BYTES]);
void t9_lookup(const char *digits, bool russian, struct t9_choices *out);
/* What may follow prev, a word in small letters, in the input language: learned pairs, then the
 * dictionary's, or its commonest words when it knows none. "." is the start of a sentence, "," a
 * comma before, "*" anything else. */
void t9_next(const char *prev, bool russian, struct t9_choices *out);
/* prev: as t9_next takes it; only a word makes a pair. */
void t9_learn(const char *prev, const char *word);
int t9_flush(void);
