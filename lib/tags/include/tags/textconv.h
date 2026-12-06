/* SPDX-License-Identifier: MIT */
/*
 * The text functions lib/tags and mediad need, until lib/text (T4.1) exists. T4.1 replaces
 * this file; the mapping is listed in doc/mediad.md ("For T4.1").
 */
#ifndef FW89_TAGS_TEXTCONV_H
#define FW89_TAGS_TEXTCONV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum tx_enc {
	TX_LATIN1,
	TX_CP1251,
	TX_UTF8,
	TX_UTF16,   /* byte order from a BOM, little endian without one */
	TX_UTF16LE,
	TX_UTF16BE,
};

/*
 * Converts n bytes of src to UTF-8 and appends them to the NUL-terminated string in dst
 * (capacity cap, NUL included). Conversion stops at the first NUL code unit. Invalid
 * sequences and unpaired surrogates become U+FFFD; control characters become spaces. The
 * result is cut on a code-point boundary. Returns the number of source bytes consumed,
 * including the terminating NUL code unit if one was found.
 */
size_t tx_append_utf8(enum tx_enc enc, const uint8_t *src, size_t n, char *dst, size_t cap);

/* True if s is valid UTF-8 (NUL bytes allowed) and contains a byte >= 0x80. */
bool tx_is_utf8_nonascii(const uint8_t *s, size_t n);

/* Decodes one code point at *p and advances *p; U+FFFD for an invalid sequence, 0 at NUL. */
uint32_t tx_utf8_next(const char **p);

/*
 * Compares for sorting: case-insensitive for Latin, Greek and Cyrillic, Latin accents folded to
 * the base letter, runs of digits compared by value ("Track 2" < "Track 10"). Equal keys are
 * ordered by their bytes, so the order is total.
 */
int tx_collate(const char *a, const char *b);

/* Case-folded code point used by tx_collate. */
uint32_t tx_fold(uint32_t cp);

#ifdef __cplusplus
}
#endif

#endif
