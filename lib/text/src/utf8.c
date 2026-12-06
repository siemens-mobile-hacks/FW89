/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

uint32_t tx_decode(const uint8_t *s, size_t n, size_t *len, bool *ok) {
	uint8_t c = s[0], lo = 0x80, hi = 0xBF;
	uint32_t cp;
	size_t need;

	*len = 1;
	*ok = true;
	if (c < 0x80)
		return c;
	if (c >= 0xC2 && c <= 0xDF) {
		need = 1;
		cp = c & 0x1Fu;
	} else if (c >= 0xE0 && c <= 0xEF) {
		need = 2;
		cp = c & 0x0Fu;
		if (c == 0xE0)
			lo = 0xA0;
		else if (c == 0xED)
			hi = 0x9F;
	} else if (c >= 0xF0 && c <= 0xF4) {
		need = 3;
		cp = c & 0x07u;
		if (c == 0xF0)
			lo = 0x90;
		else if (c == 0xF4)
			hi = 0x8F;
	} else {
		*ok = false;
		return TX_REPLACEMENT;
	}
	for (size_t i = 1; i <= need; i++) {
		if (i >= n || s[i] < lo || s[i] > hi) {
			*len = i;
			*ok = false;
			return TX_REPLACEMENT;
		}
		cp = (cp << 6) | (s[i] & 0x3Fu);
		lo = 0x80;
		hi = 0xBF;
	}
	*len = need + 1;
	return cp;
}

uint32_t tx_utf8_decode(const uint8_t *s, size_t n, size_t *len) {
	bool ok;

	return tx_decode(s, n, len, &ok);
}

size_t tx_utf8_encode(uint32_t cp, char out[4]) {
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp >= 0xD800 && cp <= 0xDFFF)
		return 0;
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	if (cp <= 0x10FFFF) {
		out[0] = (char)(0xF0 | (cp >> 18));
		out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[3] = (char)(0x80 | (cp & 0x3F));
		return 4;
	}
	return 0;
}

uint32_t tx_utf8_next(const char **p) {
	const uint8_t *s = (const uint8_t *)*p;
	size_t n = 0, k;

	if (s[0] == 0)
		return 0;
	while (n < 4 && s[n])
		n++;
	uint32_t cp = tx_utf8_decode(s, n, &k);
	*p += k;
	return cp;
}

bool tx_utf8_valid(const char *str, size_t n) {
	const uint8_t *s = (const uint8_t *)str;
	size_t i = 0, k;
	bool ok;

	while (i < n) {
		if (s[i] < 0x80) {
			i++;
			continue;
		}
		tx_decode(s + i, n - i, &k, &ok);
		if (!ok)
			return false;
		i += k;
	}
	return true;
}

bool tx_is_utf8_nonascii(const uint8_t *s, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (s[i] >= 0x80)
			return tx_utf8_valid((const char *)s + i, n - i);
	}
	return false;
}

size_t tx_utf8_length(const char *s) {
	size_t count = 0;

	while (tx_utf8_next(&s))
		count++;
	return count;
}

size_t tx_utf8_truncate(const char *str, size_t n, size_t max) {
	const uint8_t *s = (const uint8_t *)str;
	size_t k = max;

	if (n <= max)
		return n;
	while (k > 0 && max - k < 3 && (s[k] & 0xC0) == 0x80)
		k--;
	/* Stray continuation bytes are not a sequence to keep whole. */
	if (k < max && (s[k] & 0xC0) != 0xC0)
		return max;
	return k;
}

size_t tx_utf8_copy(char *dst, size_t cap, const char *src) {
	if (cap == 0)
		return 0;
	size_t n = tx_utf8_truncate(src, strnlen(src, cap), cap - 1);
	memcpy(dst, src, n);
	dst[n] = '\0';
	return n;
}
