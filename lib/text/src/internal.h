/* SPDX-License-Identifier: MIT */
#ifndef FW89_TEXT_INTERNAL_H
#define FW89_TEXT_INTERNAL_H

#include "text/text.h"

/* tx_utf8_decode, plus whether the sequence was well-formed (a literal U+FFFD is). */
uint32_t tx_decode(const uint8_t *s, size_t n, size_t *len, bool *ok);

#endif
