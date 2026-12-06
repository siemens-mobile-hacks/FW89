/* SPDX-License-Identifier: MIT */
/*
 * lib/text: UTF-8 helpers, conversion of legacy and UTF-16 text to UTF-8, and the sort order
 * used for names. Nothing here allocates or keeps state; the "legacy encoding" setting is
 * passed in by the caller (enum tx_enc), never read from a global.
 */
#ifndef FW89_TEXT_TEXT_H
#define FW89_TEXT_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TX_REPLACEMENT 0xFFFDu

enum tx_enc {
	TX_LATIN1,
	TX_CP1251,
	TX_UTF8,
	TX_UTF16, /* byte order from a BOM, little endian without one */
	TX_UTF16LE,
	TX_UTF16BE,
};

/* UTF-8 */

/*
 * Decodes one code point from s[0..n), n >= 1, and sets *len to the bytes used. An ill-formed
 * sequence gives TX_REPLACEMENT and *len covers its maximal well-formed prefix (at least 1 byte),
 * as Unicode recommends: overlongs, surrogates and values above U+10FFFF are ill-formed.
 */
uint32_t tx_utf8_decode(const uint8_t *s, size_t n, size_t *len);

/* Encodes cp into out; returns 1-4, or 0 for a surrogate or a value above U+10FFFF. */
size_t tx_utf8_encode(uint32_t cp, char out[4]);

/* Decodes the code point at *p of a NUL-terminated string and advances *p; 0 at the NUL. */
uint32_t tx_utf8_next(const char **p);

/* True if s[0..n) is well-formed UTF-8 (NUL bytes count as characters). */
bool tx_utf8_valid(const char *s, size_t n);

/* True if s[0..n) is well-formed UTF-8 and contains a byte >= 0x80. */
bool tx_is_utf8_nonascii(const uint8_t *s, size_t n);

/* Number of code points in a NUL-terminated string; an ill-formed sequence counts as one. */
size_t tx_utf8_length(const char *s);

/*
 * The longest prefix of s[0..n) that is at most max bytes and does not end inside a
 * multi-byte sequence.
 */
size_t tx_utf8_truncate(const char *s, size_t n, size_t max);

/*
 * Copies the NUL-terminated src into dst (capacity cap, NUL included), cut on a code-point
 * boundary. Returns the length copied. cap 0 writes nothing.
 */
size_t tx_utf8_copy(char *dst, size_t cap, const char *src);

/* Conversion */

/*
 * Converts n bytes of src to UTF-8 and appends them to the NUL-terminated string in dst
 * (capacity cap, NUL included). Conversion stops at the first NUL code unit. A leading BOM is
 * skipped (for UTF-16 it also sets the byte order, overriding TX_UTF16LE/BE), and so is U+FEFF
 * anywhere in UTF-16. Ill-formed sequences and unpaired surrogates become U+FFFD; control
 * characters become spaces. The result is cut on a code-point boundary. Returns the number of
 * source bytes consumed, including the terminating NUL code unit if one was found.
 */
size_t tx_append_utf8(enum tx_enc enc, const uint8_t *src, size_t n, char *dst, size_t cap);

/*
 * Recognises a byte-order mark at the start of s: sets *enc (TX_UTF8, TX_UTF16LE or TX_UTF16BE)
 * and *len (its size) and returns true; false without one.
 */
bool tx_bom(const uint8_t *s, size_t n, enum tx_enc *enc, size_t *len);

/*
 * The encoding of 8-bit text that claims no encoding: UTF-8 if it is well-formed UTF-8 with
 * non-ASCII bytes, otherwise legacy (the "legacy encoding" setting, TX_LATIN1 or TX_CP1251).
 */
enum tx_enc tx_guess_8bit(const uint8_t *s, size_t n, enum tx_enc legacy);

/* Sorting */

/*
 * Case-folded code point for sorting: Latin, Greek and Cyrillic letters fold to lower case,
 * Latin letters with accents (Latin-1 Supplement, Latin Extended-A) to their base letter, and
 * Ё to е.
 */
uint32_t tx_fold(uint32_t cp);

/*
 * Compares for sorting: by tx_fold, with runs of digits compared by value ("Track 2" <
 * "Track 10"). Keys that are equal that way are ordered by their bytes, so the order is total.
 * Returns -1, 0 or 1.
 */
int tx_collate(const char *a, const char *b);

#ifdef __cplusplus
}
#endif

#endif
