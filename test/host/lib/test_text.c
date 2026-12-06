/* SPDX-License-Identifier: MIT */
/* lib/text: UTF-8 edge cases, conversions from every supported encoding, and the sort order. */
#include <stdint.h>
#include <stdlib.h>

#include "check.h"
#include "text/text.h"

#define B(s) ((const uint8_t *)(s))

static void decode_case(const char *s, size_t n, uint32_t cp, size_t len, int line) {
	size_t k;
	uint32_t got = tx_utf8_decode(B(s), n, &k);
	if (got != cp || k != len) {
		fprintf(stderr, "line %d: decode gave U+%04X/%zu, expected U+%04X/%zu\n", line,
		        (unsigned)got, k, (unsigned)cp, len);
		failures++;
	}
}

#define DECODE(s, cp, len) decode_case(s, sizeof(s) - 1, cp, len, __LINE__)

static void test_decode(void) {
	DECODE("A", 'A', 1);
	DECODE("\xC3\xA9", 0xE9, 2);
	DECODE("\xE2\x82\xAC", 0x20AC, 3);
	DECODE("\xF0\x9F\x98\x80", 0x1F600, 4);
	DECODE("\xF4\x8F\xBF\xBF", 0x10FFFF, 4);
	DECODE("\xEF\xBF\xBD", TX_REPLACEMENT, 3);
	/* ill-formed: one U+FFFD per maximal prefix */
	DECODE("\x80", TX_REPLACEMENT, 1);
	DECODE("\xBF", TX_REPLACEMENT, 1);
	DECODE("\xC0\x80", TX_REPLACEMENT, 1);
	DECODE("\xC1\xBF", TX_REPLACEMENT, 1);
	DECODE("\xE0\x80\x80", TX_REPLACEMENT, 1);
	DECODE("\xE0\x9F\xBF", TX_REPLACEMENT, 1);
	DECODE("\xED\xA0\x80", TX_REPLACEMENT, 1); /* surrogate D800 */
	DECODE("\xED\xBF\xBF", TX_REPLACEMENT, 1);
	DECODE("\xF0\x80\x80\x80", TX_REPLACEMENT, 1);
	DECODE("\xF4\x90\x80\x80", TX_REPLACEMENT, 1);
	DECODE("\xF5\x80\x80\x80", TX_REPLACEMENT, 1);
	DECODE("\xFF", TX_REPLACEMENT, 1);
	DECODE("\xE2\x82", TX_REPLACEMENT, 2);
	DECODE("\xE2\x82\x41", TX_REPLACEMENT, 2);
	DECODE("\xF0\x9F\x98", TX_REPLACEMENT, 3);
	DECODE("\xC3\x41", TX_REPLACEMENT, 1);
}

static void test_encode(void) {
	char b[4];
	for (uint32_t cp = 0; cp <= 0x10FFFF; cp += (cp < 0x3000 ? 1 : 97)) {
		size_t n = tx_utf8_encode(cp, b), k;
		if (cp >= 0xD800 && cp <= 0xDFFF) {
			CHECK_INT(n, 0);
			continue;
		}
		uint32_t back = tx_utf8_decode(B(b), n, &k);
		if (back != cp || k != n) {
			fprintf(stderr, "round trip U+%04X failed\n", (unsigned)cp);
			failures++;
			break;
		}
	}
	CHECK_INT(tx_utf8_encode(0xD800, b), 0);
	CHECK_INT(tx_utf8_encode(0xDFFF, b), 0);
	CHECK_INT(tx_utf8_encode(0x110000, b), 0);
	CHECK_INT(tx_utf8_encode(0x10FFFF, b), 4);
}

static void test_validate(void) {
	CHECK(tx_utf8_valid("", 0));
	CHECK(tx_utf8_valid("abc", 3));
	CHECK(tx_utf8_valid("a\0b", 3));
	CHECK(tx_utf8_valid("\xEF\xBF\xBD", 3));
	CHECK(tx_utf8_valid("\xD0\x91\xF0\x9F\x98\x80", 6));
	CHECK(!tx_utf8_valid("\xD0", 1));
	CHECK(!tx_utf8_valid("\xED\xA0\x80\xED\xB0\x80", 6)); /* CESU-8 surrogate pair */
	CHECK(!tx_utf8_valid("abc\x80", 4));

	CHECK(!tx_is_utf8_nonascii(B("plain"), 5));
	CHECK(tx_is_utf8_nonascii(B("caf\xC3\xA9"), 5));
	CHECK(!tx_is_utf8_nonascii(B("caf\xE9"), 4));
	CHECK(!tx_is_utf8_nonascii(B("\xC3\xA9\xE9"), 3));

	CHECK_INT(tx_utf8_length(""), 0);
	CHECK_INT(tx_utf8_length("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"), 4);
	CHECK_INT(tx_utf8_length("\xE2\x82"), 1);

	const char *p = "\xD0\x96x";
	CHECK_INT(tx_utf8_next(&p), 0x416);
	CHECK_INT(tx_utf8_next(&p), 'x');
	CHECK_INT(tx_utf8_next(&p), 0);
	CHECK_INT(tx_utf8_next(&p), 0);
	p = "\xF0\x9F";
	CHECK_INT(tx_utf8_next(&p), TX_REPLACEMENT);
	CHECK_INT(*p, 0);
}

static void test_truncate(void) {
	const char *s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z"; /* a é € 😀 z: 1+2+3+4+1 */
	size_t n = strlen(s);
	static const size_t expect[] = {0, 1, 1, 3, 3, 3, 6, 6, 6, 6, 10, 11, 11};

	for (size_t max = 0; max < sizeof(expect) / sizeof(expect[0]); max++)
		CHECK_INT(tx_utf8_truncate(s, n, max), expect[max]);
	CHECK_INT(tx_utf8_truncate("ab\x80\x80\x80\x80", 6, 4), 4); /* stray continuations */
	CHECK_INT(tx_utf8_truncate("\x80\x80", 2, 1), 1);

	char buf[8];
	CHECK_INT(tx_utf8_copy(buf, 0, s), 0);
	CHECK_INT(tx_utf8_copy(buf, 1, s), 0);
	CHECK_STR(buf, "");
	CHECK_INT(tx_utf8_copy(buf, 3, s), 1);
	CHECK_STR(buf, "a");
	CHECK_INT(tx_utf8_copy(buf, 8, s), 6);
	CHECK_STR(buf, "a\xC3\xA9\xE2\x82\xAC");
	CHECK_INT(tx_utf8_copy(buf, 8, "short"), 5);
	CHECK_STR(buf, "short");
}

static const char *conv(enum tx_enc enc, const char *src, size_t n, size_t cap, size_t *used) {
	static char out[256];
	out[0] = '\0';
	*used = tx_append_utf8(enc, B(src), n, out, cap);
	return out;
}

static void test_convert(void) {
	size_t used;

	/* Latin-1, with cp1252's C1 range */
	CHECK_STR(conv(TX_LATIN1, "caf\xE9 \xFF", 6, 256, &used), "caf\xC3\xA9 \xC3\xBF");
	CHECK_INT(used, 6);
	CHECK_STR(conv(TX_LATIN1, "\x80\x93x\x94", 4, 256, &used),
	        "\xE2\x82\xAC\xE2\x80\x9Cx\xE2\x80\x9D");
	CHECK_STR(conv(TX_LATIN1,
	                  "a\x81"
	                  "b\x9D",
	                  4, 256, &used),
	        "a b ");
	CHECK_STR(conv(TX_LATIN1, "ab\0cd", 5, 256, &used), "ab");
	CHECK_INT(used, 3);
	CHECK_STR(conv(TX_LATIN1, "a\tb\nc\x7F", 6, 256, &used), "a b c ");

	/* cp1251 */
	CHECK_STR(conv(TX_CP1251, "\xCF\xF0\xE8\xE2\xE5\xF2", 6, 256, &used),
	        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"); /* Привет */
	CHECK_STR(conv(TX_CP1251, "\xA8\xB8\xB9\x98", 4, 256, &used),
	        "\xD0\x81\xD1\x91\xE2\x84\x96\xEF\xBF\xBD"); /* Ё ё № U+FFFD */
	CHECK_STR(conv(TX_CP1251, "\x88", 1, 256, &used), "\xE2\x82\xAC");

	/* UTF-8 passes through, cleaned */
	CHECK_STR(conv(TX_UTF8, "\xEF\xBB\xBFok", 5, 256, &used), "ok");
	CHECK_STR(conv(TX_UTF8,
	                  "a\xE2\x82"
	                  "b\xC2\x85",
	                  6, 256, &used),
	        "a\xEF\xBF\xBD"
	        "b ");
	CHECK_STR(conv(TX_UTF8, "x\0y", 3, 256, &used), "x");
	CHECK_INT(used, 2);

	/* UTF-16: BOM decides, little endian without one; U+FEFF is dropped */
	CHECK_STR(conv(TX_UTF16, "A\0\xE9\0", 4, 256, &used), "A\xC3\xA9");
	CHECK_STR(conv(TX_UTF16,
	                  "\xFF\xFE"
	                  "A\0",
	                  4, 256, &used),
	        "A");
	CHECK_STR(conv(TX_UTF16, "\xFE\xFF\0A\x04\x16", 6, 256, &used), "A\xD0\x96");
	CHECK_STR(conv(TX_UTF16BE, "\0A\0B", 4, 256, &used), "AB");
	CHECK_STR(conv(TX_UTF16LE, "A\0B\0", 4, 256, &used), "AB");
	CHECK_STR(conv(TX_UTF16LE, "\xFE\xFF\0A", 4, 256, &used), "A"); /* BOM overrides */
	CHECK_STR(conv(TX_UTF16BE,
	                  "\xFF\xFE"
	                  "A\0",
	                  4, 256, &used),
	        "A");
	CHECK_STR(conv(TX_UTF16LE,
	                  "A\0\xFF\xFE"
	                  "B\0",
	                  6, 256, &used),
	        "AB");
	/* NUL ends a value; the bytes used include it */
	CHECK_STR(conv(TX_UTF16LE, "A\0\0\0B\0", 6, 256, &used), "A");
	CHECK_INT(used, 4);
	/* surrogates */
	CHECK_STR(conv(TX_UTF16LE, "\x3D\xD8\x00\xDE", 4, 256, &used), "\xF0\x9F\x98\x80");
	CHECK_STR(conv(TX_UTF16BE, "\xD8\x3D\xDE\x00", 4, 256, &used), "\xF0\x9F\x98\x80");
	CHECK_STR(conv(TX_UTF16LE, "\x3D\xD8", 2, 256, &used), "\xEF\xBF\xBD");
	CHECK_STR(conv(TX_UTF16LE,
	                  "\x3D\xD8"
	                  "A\0",
	                  4, 256, &used),
	        "\xEF\xBF\xBD"
	        "A");
	CHECK_STR(conv(TX_UTF16LE,
	                  "\x00\xDE"
	                  "A\0",
	                  4, 256, &used),
	        "\xEF\xBF\xBD"
	        "A");
	CHECK_STR(conv(TX_UTF16LE, "\x3D\xD8\x3D\xD8\x00\xDE", 6, 256, &used),
	        "\xEF\xBF\xBD\xF0\x9F\x98\x80");
	CHECK_STR(conv(TX_UTF16LE, "A\0B", 3, 256, &used), "A"); /* odd byte ignored */
	CHECK_INT(used, 3);

	/* capacity: cut on a code-point boundary, nothing after the cut */
	CHECK_STR(conv(TX_UTF8,
	                  "a\xC3\xA9\xE2\x82\xAC"
	                  "b",
	                  7, 4, &used),
	        "a\xC3\xA9");
	CHECK_STR(conv(TX_UTF8,
	                  "a\xE2\x82\xAC"
	                  "b",
	                  5, 4, &used),
	        "a");
	CHECK_STR(conv(TX_CP1251, "\xC0\xC1\xC2", 3, 6, &used), "\xD0\x90\xD0\x91");
	conv(TX_LATIN1, "abc", 3, 0, &used);
	CHECK_INT(used, 3);

	/* appending */
	char buf[8] = "ab";
	tx_append_utf8(TX_LATIN1, B("cdefghij"), 8, buf, sizeof(buf));
	CHECK_STR(buf, "abcdefg");
}

static void test_detect(void) {
	enum tx_enc enc;
	size_t len;

	CHECK(tx_bom(B("\xEF\xBB\xBFx"), 4, &enc, &len) && enc == TX_UTF8 && len == 3);
	CHECK(tx_bom(B("\xFF\xFE"), 2, &enc, &len) && enc == TX_UTF16LE && len == 2);
	CHECK(tx_bom(B("\xFE\xFF"), 2, &enc, &len) && enc == TX_UTF16BE && len == 2);
	CHECK(!tx_bom(B("\xEF\xBB"), 2, &enc, &len));
	CHECK(!tx_bom(B("ab"), 2, &enc, &len));
	CHECK(!tx_bom(B(""), 0, &enc, &len));

	CHECK_INT(tx_guess_8bit(B("ascii"), 5, TX_CP1251), TX_CP1251);
	CHECK_INT(tx_guess_8bit(B("\xD0\x96"), 2, TX_CP1251), TX_UTF8);
	CHECK_INT(tx_guess_8bit(B("\xC6\xE6"), 2, TX_CP1251), TX_CP1251);
	CHECK_INT(tx_guess_8bit(B("\xC6\xE6"), 2, TX_LATIN1), TX_LATIN1);
}

static int cmp(const void *a, const void *b) {
	return tx_collate(*(const char *const *)a, *(const char *const *)b);
}

static void test_collate(void) {
	CHECK_INT(tx_fold('Q'), 'q');
	CHECK_INT(tx_fold(0xC9), 'e');    /* É */
	CHECK_INT(tx_fold(0x160), 's');   /* Š */
	CHECK_INT(tx_fold(0xDF), 's');    /* ß */
	CHECK_INT(tx_fold(0xD7), 0xD7);   /* × */
	CHECK_INT(tx_fold(0x416), 0x436); /* Ж */
	CHECK_INT(tx_fold(0x401), 0x435); /* Ё */
	CHECK_INT(tx_fold(0x451), 0x435); /* ё */
	CHECK_INT(tx_fold(0x40E), 0x45E); /* Ў */
	CHECK_INT(tx_fold(0x490), 0x491); /* Ґ */
	CHECK_INT(tx_fold(0x4C1), 0x4C2); /* Ӂ */
	CHECK_INT(tx_fold(0x3A3), 0x3C3); /* Σ */
	CHECK_INT(tx_fold(0x3C2), 0x3C3); /* ς */
	CHECK_INT(tx_fold(0x4E00), 0x4E00);

	CHECK_INT(tx_collate("Track 2", "Track 10"), -1);
	CHECK_INT(tx_collate("Track 10", "track 9"), 1);
	CHECK_INT(tx_collate("a02", "a2"), -1); /* equal by value, then by bytes */
	CHECK_INT(tx_collate("abc", "abc"), 0);
	CHECK_INT(tx_collate("ABC", "abc"), -1);
	CHECK_INT(tx_collate("abc", "ABD"), -1);
	CHECK_INT(tx_collate("\xC3\x89mile", "emile"), 1); /* equal folded: by bytes */
	CHECK_INT(tx_collate("\xC3\x89mile", "emilf"), -1);
	CHECK_INT(tx_collate("ab", "abc"), -1);
	CHECK_INT(tx_collate("", "a"), -1);
	CHECK_INT(tx_collate("\xD0\x81\xD0\xB6", "\xD0\xB5\xD0\xB7"), -1); /* Ёж < ез */
	CHECK_INT(tx_collate("\xD0\xAF", "\xD0\xB0"), 1);                  /* Я > а */
	CHECK_INT(tx_collate("Zebra", "\xD0\x90"), -1);                    /* Latin before Cyrillic */
	CHECK_INT(tx_collate("99999999999999999999", "100000000000000000000"), -1);

	/* A total order: sorting is stable under shuffling, and every pair is antisymmetric. */
	const char *names[] = {"track 1", "Track 01", "track 10", "Track 2", "\xC3\xA9t\xC3\xA9", "ete",
	        "Ete", "\xD0\x91\xD0\xBE\xD1\x80\xD0\xB8\xD1\x81", "\xD0\xB1\xD0\xBE\xD1\x80", "", "0",
	        "00", "a", "A", "\xCE\xA9mega", "\xCF\x89mega", "abc\xE2\x82", "abc"};
	size_t n = sizeof(names) / sizeof(names[0]);
	const char *a[sizeof(names) / sizeof(names[0])], *b[sizeof(names) / sizeof(names[0])];
	for (size_t i = 0; i < n; i++) {
		for (size_t j = 0; j < n; j++) {
			int x = tx_collate(names[i], names[j]), y = tx_collate(names[j], names[i]);
			if (x != -y || ((i == j) != (x == 0))) {
				fprintf(stderr, "collate(%zu, %zu) = %d, reverse %d\n", i, j, x, y);
				failures++;
			}
		}
	}
	memcpy(a, names, sizeof(a));
	for (size_t i = 0; i < n; i++)
		b[i] = names[(i * 7 + 3) % n];
	qsort(a, n, sizeof(a[0]), cmp);
	qsort(b, n, sizeof(b[0]), cmp);
	CHECK(memcmp(a, b, sizeof(a)) == 0);
	for (size_t i = 1; i < n; i++)
		CHECK(tx_collate(a[i - 1], a[i]) < 0);
}

int main(void) {
	test_decode();
	test_encode();
	test_validate();
	test_truncate();
	test_convert();
	test_detect();
	test_collate();
	return check_result("test_text");
}
