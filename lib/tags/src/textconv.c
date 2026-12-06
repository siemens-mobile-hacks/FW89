/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "tags/textconv.h"

#define REPLACEMENT 0xFFFDu

/* cp1251 0x80-0xBF; 0xC0-0xFF map to U+0410-U+044F. 0x98 is unassigned. */
/* clang-format off */
static const uint16_t cp1251_high[64] = {
	0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
	0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
	0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	REPLACEMENT, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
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
	if (cp < 0x20 || cp == 0x7F)
		cp = ' ';
	if (cp >= 0xD800 && cp <= 0xDFFF)
		cp = REPLACEMENT;
	if (cp < 0x80) {
		b[0] = (char)cp;
		k = 1;
	} else if (cp < 0x800) {
		b[0] = (char)(0xC0 | (cp >> 6));
		b[1] = (char)(0x80 | (cp & 0x3F));
		k = 2;
	} else if (cp < 0x10000) {
		b[0] = (char)(0xE0 | (cp >> 12));
		b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		b[2] = (char)(0x80 | (cp & 0x3F));
		k = 3;
	} else if (cp <= 0x10FFFF) {
		b[0] = (char)(0xF0 | (cp >> 18));
		b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		b[3] = (char)(0x80 | (cp & 0x3F));
		k = 4;
	} else {
		put(o, REPLACEMENT);
		return;
	}
	if (o->len + k + 1 > o->cap) {
		o->full = true;
		return;
	}
	memcpy(o->dst + o->len, b, k);
	o->len += k;
	o->dst[o->len] = '\0';
}

/* Decodes one UTF-8 sequence from s[0..n); sets *k to the bytes used (at least 1). */
static uint32_t utf8_decode(const uint8_t *s, size_t n, size_t *k) {
	uint32_t cp, min;
	size_t len, i;

	*k = 1;
	if (s[0] < 0x80)
		return s[0];
	if ((s[0] & 0xE0) == 0xC0) {
		len = 2;
		cp = s[0] & 0x1F;
		min = 0x80;
	} else if ((s[0] & 0xF0) == 0xE0) {
		len = 3;
		cp = s[0] & 0x0F;
		min = 0x800;
	} else if ((s[0] & 0xF8) == 0xF0) {
		len = 4;
		cp = s[0] & 0x07;
		min = 0x10000;
	} else {
		return REPLACEMENT;
	}
	if (len > n)
		return REPLACEMENT;
	for (i = 1; i < len; i++) {
		if ((s[i] & 0xC0) != 0x80)
			return REPLACEMENT;
		cp = (cp << 6) | (s[i] & 0x3F);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		return REPLACEMENT;
	*k = len;
	return cp;
}

size_t tx_append_utf8(enum tx_enc enc, const uint8_t *src, size_t n, char *dst, size_t cap) {
	struct out o = {dst, 0, cap, cap == 0};
	size_t i = 0;
	bool be = enc == TX_UTF16BE;

	if (cap > 0) {
		o.len = strnlen(dst, cap - 1);
		dst[o.len] = '\0';
	}

	switch (enc) {
		case TX_LATIN1:
		case TX_CP1251:
			for (; i < n; i++) {
				uint8_t c = src[i];
				if (c == 0)
					return i + 1;
				if (enc == TX_CP1251 && c >= 0xC0)
					put(&o, 0x0410u + (c - 0xC0u));
				else if (enc == TX_CP1251 && c >= 0x80)
					put(&o, cp1251_high[c - 0x80]);
				else
					put(&o, c);
			}
			return i;
		case TX_UTF8:
			while (i < n) {
				size_t k;
				uint32_t cp;
				if (src[i] == 0)
					return i + 1;
				cp = utf8_decode(src + i, n - i, &k);
				put(&o, cp);
				i += k;
			}
			return i;
		case TX_UTF16:
			if (n >= 2 && src[0] == 0xFE && src[1] == 0xFF) {
				be = true;
				i = 2;
			} else if (n >= 2 && src[0] == 0xFF && src[1] == 0xFE) {
				i = 2;
			}
			/* fall through */
		case TX_UTF16LE:
		case TX_UTF16BE:
			while (i + 1 < n) {
				uint32_t u = be ? (uint32_t)(src[i] << 8 | src[i + 1])
				                : (uint32_t)(src[i + 1] << 8 | src[i]);
				i += 2;
				if (u == 0)
					return i;
				if (u == 0xFEFF)
					continue;
				if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
					uint32_t l = be ? (uint32_t)(src[i] << 8 | src[i + 1])
					                : (uint32_t)(src[i + 1] << 8 | src[i]);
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

bool tx_is_utf8_nonascii(const uint8_t *s, size_t n) {
	bool high = false;
	size_t i = 0;

	while (i < n) {
		size_t k;
		if (s[i] < 0x80) {
			i++;
			continue;
		}
		high = true;
		if (utf8_decode(s + i, n - i, &k) == REPLACEMENT && k == 1)
			return false;
		i += k;
	}
	return high;
}

uint32_t tx_utf8_next(const char **p) {
	const uint8_t *s = (const uint8_t *)*p;
	size_t n = 0, k;
	uint32_t cp;

	if (s[0] == 0)
		return 0;
	while (n < 4 && s[n])
		n++;
	cp = utf8_decode(s, n, &k);
	*p += k;
	return cp;
}

static const char latin1_base[65] =
        "aaaaaaaceeeeiiiidnooooo\xd7ouuuuy\xfesaaaaaaaceeeeiiiidnooooo\xf7ouuuuy\xfey";
static const char latin_ext_a_base[129] = "aaaaaaccccccccdd"
                                          "ddeeeeeeeeeegggg"
                                          "gggghhhhiiiiiiii"
                                          "iiiijjkkklllllll"
                                          "lllnnnnnnnnnoooo"
                                          "oooorrrrrrssssss"
                                          "ssttttttuuuuuuuu"
                                          "uuuuwwyyyzzzzzzs";

uint32_t tx_fold(uint32_t cp) {
	if (cp >= 'A' && cp <= 'Z')
		return cp + 0x20;
	if (cp < 0xC0)
		return cp;
	if (cp <= 0xFF) {
		uint8_t b = (uint8_t)latin1_base[cp - 0xC0];
		return b;
	}
	if (cp <= 0x17F)
		return (uint8_t)latin_ext_a_base[cp - 0x100];
	if (cp >= 0x391 && cp <= 0x3A9 && cp != 0x3A2)
		return cp + 0x20;
	if (cp == 0x401 || cp == 0x451)
		return 0x435;
	if (cp >= 0x400 && cp <= 0x40F)
		return cp + 0x50;
	if (cp >= 0x410 && cp <= 0x42F)
		return cp + 0x20;
	if ((cp >= 0x460 && cp <= 0x481) || (cp >= 0x48A && cp <= 0x4BF) ||
	        (cp >= 0x4D0 && cp <= 0x4FF))
		return cp | 1;
	if (cp >= 0x4C1 && cp <= 0x4CE && (cp & 1))
		return cp + 1;
	return cp;
}

static bool is_digit(char c) {
	return c >= '0' && c <= '9';
}

int tx_collate(const char *a, const char *b) {
	const char *pa = a, *pb = b;

	while (*pa && *pb) {
		if (is_digit(*pa) && is_digit(*pb)) {
			const char *ea, *eb;
			size_t la, lb;
			while (*pa == '0' && is_digit(pa[1]))
				pa++;
			while (*pb == '0' && is_digit(pb[1]))
				pb++;
			for (ea = pa; is_digit(*ea); ea++)
				;
			for (eb = pb; is_digit(*eb); eb++)
				;
			la = (size_t)(ea - pa);
			lb = (size_t)(eb - pb);
			if (la != lb)
				return la < lb ? -1 : 1;
			int c = memcmp(pa, pb, la);
			if (c)
				return c < 0 ? -1 : 1;
			pa = ea;
			pb = eb;
			continue;
		}
		uint32_t ca = tx_fold(tx_utf8_next(&pa));
		uint32_t cb = tx_fold(tx_utf8_next(&pb));
		if (ca != cb)
			return ca < cb ? -1 : 1;
	}
	if (*pa || *pb)
		return *pa ? 1 : -1;
	int c = strcmp(a, b);
	return c < 0 ? -1 : c > 0;
}
