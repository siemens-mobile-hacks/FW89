/* SPDX-License-Identifier: MIT */
/* The encodings of web pages (charset.h): UTF-8, Windows-1251, KOI8-R and -U, Latin-1. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "charset.h"

#define META_WITHIN 2048 /* bytes of a page looked through for its <meta> */

/* From 0x80 on; Windows-1251's letters from 0xC0 follow Unicode's order, Windows-1252 is Latin-1
   from 0xA0. KOI8-U has four letters more than KOI8-R, in the place of line drawings. */
/* clang-format off */
static const uint16_t CP1251[64] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
        0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
        0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
        0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
};
static const uint16_t CP1252[32] = {
        0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
        0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};
static const uint16_t KOI8[128] = {
        0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518, 0x251C, 0x2524,
        0x252C, 0x2534, 0x253C, 0x2580, 0x2584, 0x2588, 0x258C, 0x2590,
        0x2591, 0x2592, 0x2593, 0x2320, 0x25A0, 0x2219, 0x221A, 0x2248,
        0x2264, 0x2265, 0x00A0, 0x2321, 0x00B0, 0x00B2, 0x00B7, 0x00F7,
        0x2550, 0x2551, 0x2552, 0x0451, 0x0454, 0x2554, 0x0456, 0x0457,
        0x2557, 0x2558, 0x2559, 0x255A, 0x255B, 0x0491, 0x255D, 0x255E,
        0x255F, 0x2560, 0x2561, 0x0401, 0x0404, 0x2563, 0x0406, 0x0407,
        0x2566, 0x2567, 0x2568, 0x2569, 0x256A, 0x0490, 0x256C, 0x00A9,
        0x044E, 0x0430, 0x0431, 0x0446, 0x0434, 0x0435, 0x0444, 0x0433,
        0x0445, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E,
        0x043F, 0x044F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0436, 0x0432,
        0x044C, 0x044B, 0x0437, 0x0448, 0x044D, 0x0449, 0x0447, 0x044A,
        0x042E, 0x0410, 0x0411, 0x0426, 0x0414, 0x0415, 0x0424, 0x0413,
        0x0425, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E,
        0x041F, 0x042F, 0x0420, 0x0421, 0x0422, 0x0423, 0x0416, 0x0412,
        0x042C, 0x042B, 0x0417, 0x0428, 0x042D, 0x0429, 0x0427, 0x042A,
};
/* clang-format on */

enum encoding {
	UTF8,
	WINDOWS_1251,
	KOI8_RU,
	LATIN,
	UNKNOWN
};

static const struct {
	const char *name;
	enum encoding encoding;
} names[] = {{"utf-8", UTF8}, {"utf8", UTF8}, {"us-ascii", UTF8}, {"ascii", UTF8},
        {"windows-1251", WINDOWS_1251}, {"cp1251", WINDOWS_1251}, {"cp-1251", WINDOWS_1251},
        {"win-1251", WINDOWS_1251}, {"x-cp1251", WINDOWS_1251}, {"koi8-r", KOI8_RU},
        {"koi8-u", KOI8_RU}, {"koi8r", KOI8_RU}, {"koi8", KOI8_RU}, {"iso-8859-1", LATIN},
        {"iso-8859-15", LATIN}, {"latin1", LATIN}, {"windows-1252", LATIN}, {"cp1252", LATIN}};

/* The last character may be cut off, after a whole one. */
static bool utf8_valid(const unsigned char *s, size_t n) {
	size_t i = 0;
	bool whole = false;
	while (i < n) {
		unsigned char c = s[i];
		size_t more = c < 0x80                ? 0
		              : c >= 0xC2 && c < 0xE0 ? 1
		              : (c & 0xF0) == 0xE0    ? 2
		              : c >= 0xF0 && c < 0xF5 ? 3
		                                      : 4;
		if (more == 4)
			return false;
		for (size_t k = 1; k <= more; k++) {
			if (i + k >= n)
				return whole;
			if ((s[i + k] & 0xC0) != 0x80)
				return false;
		}
		whole |= more > 0;
		i += more + 1;
	}
	return true;
}

/* The value after "charset=" in s[0..n), or false. */
static bool find_charset(const char *s, size_t n, char name[CHARSET_NAME_MAX]) {
	static const char key[] = "charset";
	for (size_t i = 0; i + sizeof(key) - 1 < n; i++) {
		if (strncasecmp(s + i, key, sizeof(key) - 1))
			continue;
		size_t p = i + sizeof(key) - 1, k = 0;
		while (p < n && s[p] == ' ')
			p++;
		if (p >= n || s[p] != '=')
			continue;
		p++;
		while (p < n && (s[p] == ' ' || s[p] == '"' || s[p] == '\''))
			p++;
		while (p < n && k + 1 < CHARSET_NAME_MAX && s[p] > ' ' && !strchr("\"';/>,", s[p]))
			name[k++] = s[p++];
		name[k] = 0;
		if (k)
			return true;
	}
	return false;
}

/* The charset of a <meta> tag. */
static bool find_meta(const char *s, size_t n, char name[CHARSET_NAME_MAX]) {
	for (size_t i = 0; i + 5 < n; i++) {
		if (strncasecmp(s + i, "<meta", 5))
			continue;
		const char *end = memchr(s + i, '>', n - i);
		size_t len = end ? (size_t)(end - (s + i)) : n - i;
		if (find_charset(s + i, len, name))
			return true;
		i += len;
	}
	return false;
}

static uint32_t decode(enum encoding e, unsigned char c) {
	if (c < 0x80)
		return c;
	if (e == KOI8_RU)
		return KOI8[c - 0x80];
	if (e == WINDOWS_1251)
		return c >= 0xC0 ? 0x0410u + c - 0xC0u : CP1251[c - 0x80];
	return c < 0xA0 ? CP1252[c - 0x80] : c;
}

char *charset_utf8(char *body, size_t *len, const char *content_type, bool html,
        char unknown[CHARSET_NAME_MAX]) {
	const unsigned char *s = (const unsigned char *)body;
	char name[CHARSET_NAME_MAX] = "";
	enum encoding e = UTF8;
	size_t n = *len, letters = 0;

	unknown[0] = 0;
	for (size_t i = 0; i < n; i++)
		letters += s[i] >= 0x80;
	if (!letters)
		return body;
	if (find_charset(content_type, strlen(content_type), name) ||
	        (html && find_meta(body, n < META_WITHIN ? n : META_WITHIN, name))) {
		e = UNKNOWN;
		for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
			if (!strcasecmp(name, names[i].name))
				e = names[i].encoding;
	}
	/* UTF-8 tells itself from the others, whatever an unknown name says. */
	if (e == UNKNOWN || e == UTF8) {
		if (utf8_valid(s, n))
			return body;
		if (e == UNKNOWN) {
			strcpy(unknown, name);
			return NULL;
		}
		if (!name[0])
			e = WINDOWS_1251;
		else
			return body;
	}
	char *out = malloc(n + 2 * letters + 1);
	if (!out)
		return NULL;
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		uint32_t cp = decode(e, s[i]);
		if (cp < 0x80) {
			out[k++] = (char)cp;
		} else if (cp < 0x800) {
			out[k++] = (char)(0xC0 | cp >> 6);
			out[k++] = (char)(0x80 | (cp & 0x3F));
		} else {
			out[k++] = (char)(0xE0 | cp >> 12);
			out[k++] = (char)(0x80 | (cp >> 6 & 0x3F));
			out[k++] = (char)(0x80 | (cp & 0x3F));
		}
	}
	out[k] = 0;
	free(body);
	*len = k;
	return out;
}
