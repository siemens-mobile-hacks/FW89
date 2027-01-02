/* SPDX-License-Identifier: MIT */
/*
 * What the SK65's letter keyboard types, without any drawing (doc/hw/sgold-sk65.md facts 11-13). A
 * key is its Latin character as input_letter() (platform/input.h) gives it: 'a'-'z' , . ? -
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The small letter or mark of a key, UTF-8, or NULL. russian: the alphabet. keycaps_ru: the phone has
   the Russian keycaps. symbol: with the symbol key. */
const char *qw_text(int key, bool russian, bool keycaps_ru, bool symbol);
/* What a held key has instead of this small letter or mark, or NULL. */
const char *qw_held(uint32_t c);
