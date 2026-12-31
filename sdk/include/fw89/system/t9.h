/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif


#define FW89_T9_LENGTH 24
#define FW89_T9_BYTES  (2 * FW89_T9_LENGTH + 1)

/* Personal dictionary, on the UI thread. Words are 2..24 English or Russian letters.
   Read in most-recent order, returning false past the last word. Changes return negative
   errno on failure. Passing NULL to delete clears words and next-word history together. */
bool fw89_t9_dictionary_get_word(unsigned index, char *word, size_t capacity);
int fw89_t9_dictionary_add_word(const char *word);
int fw89_t9_delete(const char *word);
/* Learns the words of a name the user has saved, as if they had been typed in a message: not while
   learning is off. (SDK 0.85) */
void fw89_t9_dictionary_learn_name(const char *name);

#ifdef __cplusplus
}
#endif
