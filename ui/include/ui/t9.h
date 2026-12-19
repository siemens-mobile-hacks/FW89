/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/t9.h>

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
void t9_next(const char *prev, struct t9_choices *out);
void t9_learn(const char *prev, const char *word);
int t9_flush(void);
