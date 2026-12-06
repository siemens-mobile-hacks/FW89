/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "internal.h"

/*
 * Latin-1 text with bytes 0x80-0x9F is in practice Windows-1252: those bytes are C1 controls
 * in ISO 8859-1 and never meant as such. The five bytes cp1252 leaves undefined stay controls.
 */
/* clang-format off */
static const uint16_t cp1252_c1[32] = {
	0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
	0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
	0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

/* cp1251 0x80-0xBF; 0xC0-0xFF map to U+0410-U+044F. 0x98 is unassigned. */
static const uint16_t cp1251_high[64] = {
	0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
	0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
	0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	TX_REPLACEMENT, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
	0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
	0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
	0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
	0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
};
/* clang-format on */

struct out {
	char *dst;
	size_t len, cap;
	bool full;
};

static void put(struct out *o, uint32_t cp) {
	char b[4];
	size_t k;

	if (o->full)
		return;
	if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F))
		cp = ' ';
	k = tx_utf8_encode(cp, b);
	if (k == 0)
		k = tx_utf8_encode(TX_REPLACEMENT, b);
	if (o->len + k + 1 > o->cap) {
		o->full = true;
		return;
	}
	memcpy(o->dst + o->len, b, k);
	o->len += k;
	o->dst[o->len] = '\0';
}

static uint32_t from_8bit(enum tx_enc enc, uint8_t c) {
	if (c < 0x80)
		return c;
	if (enc == TX_CP1251)
		return c >= 0xC0 ? 0x0410u + (c - 0xC0u) : cp1251_high[c - 0x80];
	return c < 0xA0 ? cp1252_c1[c - 0x80] : c;
}

static uint32_t unit16(const uint8_t *s, bool be) {
	return be ? (uint32_t)(s[0] << 8 | s[1]) : (uint32_t)(s[1] << 8 | s[0]);
}

size_t tx_append_utf8(enum tx_enc enc, const uint8_t *src, size_t n, char *dst, size_t cap) {
	struct out o = {dst, 0, cap, cap == 0};
	size_t i = 0, k;
	enum tx_enc bom;
	bool be = enc == TX_UTF16BE;

	if (cap > 0) {
		o.len = strnlen(dst, cap - 1);
		dst[o.len] = '\0';
	}

	switch (enc) {
		case TX_LATIN1:
		case TX_CP1251:
			for (; i < n; i++) {
				if (src[i] == 0)
					return i + 1;
				put(&o, from_8bit(enc, src[i]));
			}
			return i;
		case TX_UTF8:
			if (tx_bom(src, n, &bom, &k) && bom == TX_UTF8)
				i = k;
			while (i < n) {
				if (src[i] == 0)
					return i + 1;
				put(&o, tx_utf8_decode(src + i, n - i, &k));
				i += k;
			}
			return i;
		case TX_UTF16:
		case TX_UTF16LE:
		case TX_UTF16BE:
			if (tx_bom(src, n, &bom, &k) && bom != TX_UTF8) {
				be = bom == TX_UTF16BE;
				i = k;
			}
			while (i + 1 < n) {
				uint32_t u = unit16(src + i, be);
				i += 2;
				if (u == 0)
					return i;
				if (u == 0xFEFF)
					continue;
				if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
					uint32_t l = unit16(src + i, be);
					if (l >= 0xDC00 && l <= 0xDFFF) {
						i += 2;
						u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00);
					}
				}
				put(&o, u);
			}
			return n;
	}
	return n;
}

bool tx_bom(const uint8_t *s, size_t n, enum tx_enc *enc, size_t *len) {
	if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {
		*enc = TX_UTF8;
		*len = 3;
		return true;
	}
	if (n >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) || (s[0] == 0xFE && s[1] == 0xFF))) {
		*enc = s[0] == 0xFE ? TX_UTF16BE : TX_UTF16LE;
		*len = 2;
		return true;
	}
	return false;
}

enum tx_enc tx_guess_8bit(const uint8_t *s, size_t n, enum tx_enc legacy) {
	return tx_is_utf8_nonascii(s, n) ? TX_UTF8 : legacy;
}
