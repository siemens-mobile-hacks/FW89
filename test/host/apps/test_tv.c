/* SPDX-License-Identifier: MIT */
/*
 * The viewer's logic (apps/viewer/tv.c): text detection, decoding, wrapping in windows of the
 * file (forward and backward agree, long lines past the anchors, every encoding) and hex rows.
 * Usage: test_tv WORKDIR
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tv.h"

static int failures;
static char work[512];

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)
#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                          \
		long long a_ = (long long)(a), b_ = (long long)(b);                                       \
		if (a_ != b_) {                                                                           \
			fprintf(stderr, "%s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); \
			failures++;                                                                           \
		}                                                                                         \
	} while (0)
#define CHECK_STR(a, b)                                                                        \
	do {                                                                                       \
		if (strcmp((a), (b))) {                                                                \
			fprintf(stderr, "%s:%d: \"%s\", expected \"%s\"\n", __FILE__, __LINE__, (a), (b)); \
			failures++;                                                                        \
		}                                                                                      \
	} while (0)

static struct tv_detect detect(const void *p, size_t n, bool cut) {
	struct tv_detect d;
	tv_detect(p, n, cut, &d);
	return d;
}

/* "Привет, мир" in Windows-1251 and UTF-8. */
static const char cp1251_text[] =
        "\xcf\xf0\xe8\xe2\xe5\xf2, \xec\xe8\xf0\r\n\xa8\xeb\xea\xe0 \xb9 5\n";
static const char utf8_text[] = "Привет, мир\r\nЁлка № 5\n";

static void test_detect(void) {
	struct tv_detect d = detect("", 0, false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF8);

	d = detect("Hello\tworld\r\n\f", 14, false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF8);
	CHECK_EQ(d.bom, 0);

	d = detect(utf8_text, strlen(utf8_text), false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF8);

	d = detect("\xef\xbb\xbfhi", 5, false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF8);
	CHECK_EQ(d.bom, 3);

	d = detect("\xff\xfeh\0i\0", 6, false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF16LE);
	CHECK_EQ(d.bom, 2);

	d = detect("\xfe\xff\0h\0i", 6, false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF16BE);
	CHECK_EQ(d.bom, 2);

	/* UTF-16 without a BOM has NULs: binary. */
	d = detect("h\0i\0", 4, false);
	CHECK(!d.text);

	d = detect(cp1251_text, strlen(cp1251_text), false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_CP1251);

	/* A UTF-8 sequence cut by the sample's end: still UTF-8 when the file goes on. */
	const char *cut = "abc \xd0\x9f\xd1"; /* "abc П" and half of "р" */
	d = detect(cut, strlen(cut), true);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_UTF8);
	const char *cut3 = "abc \xe2\x82"; /* two of the three bytes of "€" */
	d = detect(cut3, strlen(cut3), true);
	CHECK_EQ(d.enc, TV_UTF8);
	/* ... but the file's own end: not UTF-8, so 8-bit text. */
	d = detect(cut, strlen(cut), false);
	CHECK(d.text);
	CHECK_EQ(d.enc, TV_CP1251);

	/* Binary: a NUL, or 8-bit with control bytes. */
	d = detect("GIF89a\x01\0\x02", 9, false);
	CHECK(!d.text);
	d = detect("\xcf\xf0\xe8\x1b\xe2\xe5\xf2", 7, false);
	CHECK(!d.text);

	/* UTF-8 with an escape sequence in a long line: text; with many control bytes: binary. */
	char buf[256];
	memset(buf, 'a', sizeof(buf));
	buf[10] = 0x1b;
	d = detect(buf, sizeof(buf), false);
	CHECK(d.text);
	for (int i = 0; i < 64; i++)
		buf[i * 4] = (char)(1 + i % 8);
	d = detect(buf, sizeof(buf), false);
	CHECK(!d.text);

	/* An overlong or surrogate in UTF-8 isn't UTF-8. */
	d = detect("a\xc0\x80z", 4, false);
	CHECK_EQ(d.enc, TV_CP1251);
	d = detect("a\xed\xa0\x80z", 5, false);
	CHECK_EQ(d.enc, TV_CP1251);
}

static void test_decode(void) {
	uint32_t cp;
	const uint8_t b[] = {0xA8, 0xB9, 0xC0, 0xFF, 0x88, 0x98, 0x41};
	const uint32_t want[] = {0x401, 0x2116, 0x410, 0x44F, 0x20AC, '?', 'A'};
	for (unsigned i = 0; i < sizeof(b); i++) {
		CHECK_EQ(tv_decode(TV_CP1251, b + i, 1, &cp), 1);
		CHECK_EQ(cp, want[i]);
	}
	CHECK_EQ(tv_decode(TV_UTF8, (const uint8_t *)"\xd0\x81", 2, &cp), 2);
	CHECK_EQ(cp, 0x401);
	CHECK_EQ(tv_decode(TV_UTF8, (const uint8_t *)"\xf0\x9f\x98\x80", 4, &cp), 4);
	CHECK_EQ(cp, 0x1F600);
	CHECK_EQ(tv_decode(TV_UTF8, (const uint8_t *)"\xd0", 1, &cp), 1);
	CHECK_EQ(cp, '?');
	CHECK_EQ(tv_decode(TV_UTF8, (const uint8_t *)"\x80", 1, &cp), 1);
	CHECK_EQ(cp, '?');
	CHECK_EQ(tv_decode(TV_UTF16LE, (const uint8_t *)"\x3d\xd8\x00\xde", 4, &cp), 4);
	CHECK_EQ(cp, 0x1F600);
	CHECK_EQ(tv_decode(TV_UTF16BE, (const uint8_t *)"\xd8\x3d\xde\x00", 4, &cp), 4);
	CHECK_EQ(cp, 0x1F600);
	CHECK_EQ(tv_decode(TV_UTF16BE, (const uint8_t *)"\xd8\x3d\x00\x41", 4, &cp), 2);
	CHECK_EQ(cp, '?');
	CHECK_EQ(tv_decode(TV_UTF16LE, (const uint8_t *)"\x01\x04", 2, &cp), 2);
	CHECK_EQ(cp, 0x401);
}

/* --- Layout ---------------------------------------------------------------------------------- */

/* Every character 1 px, but 'W' and Cyrillic 2. */
static int measure(void *ctx, const char *u, size_t n) {
	(void)ctx;
	if (n == 1)
		return u[0] == 'W' ? 2 : 1;
	return (unsigned char)u[0] == 0xD0 || (unsigned char)u[0] == 0xD1 ? 2 : 1;
}

struct file {
	int fd;
	struct tv_win win;
	struct tv_text t;
};

static void file_open(
        struct file *f, const char *name, const void *data, size_t n, enum tv_enc enc, int width) {
	char path[600];
	snprintf(path, sizeof(path), "%s/%s", work, name);
	FILE *o = fopen(path, "wb");
	CHECK(o && fwrite(data, 1, n, o) == n);
	fclose(o);
	f->fd = open(path, O_RDONLY);
	CHECK(f->fd >= 0);
	CHECK_EQ(tv_win_open(&f->win, f->fd, n), 0);
	tv_text_init(&f->t, &f->win, enc, width, measure, NULL);
}

static void file_close(struct file *f) {
	tv_win_close(&f->win);
	close(f->fd);
}

static void test_wrap(void) {
	struct file f;
	char line[TV_LINE];
	const char *s = "one two three\r\n\tx\nWWWWWW\n\nabcdefghijklmn";
	file_open(&f, "wrap.txt", s, strlen(s), TV_UTF8, 10);
	uint64_t p = tv_line(&f.t, 0, line);
	CHECK_STR(line, "one two ");
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "three");
	CHECK_EQ(p, 15);
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "    x"); /* a tab to the first stop, 4 spaces */
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "WWWWW");
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "W");
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "");
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "abcdefghij");
	p = tv_line(&f.t, p, line);
	CHECK_STR(line, "klmn");
	CHECK_EQ(p, strlen(s));
	CHECK_EQ(tv_back(&f.t, p, 1), p - 4);
	CHECK_EQ(tv_back(&f.t, p, 3), p - 15);
	CHECK_EQ(tv_back(&f.t, p, 100), 0);
	CHECK_EQ(tv_line_of(&f.t, 2), 0);
	CHECK_EQ(tv_line_of(&f.t, 9), 8);
	CHECK_EQ(tv_line_of(&f.t, 13), 8); /* the CR */
	CHECK_EQ(tv_line_of(&f.t, 14), 8); /* its LF */
	file_close(&f);

	/* Control characters show as '?', a BOM inside is skipped. */
	const char *c = "a\x01\xef\xbb\xbf"
	                "b\x1b";
	file_open(&f, "ctl.txt", c, strlen(c), TV_UTF8, 10);
	tv_line(&f.t, 0, line);
	CHECK_STR(line, "a?b?");
	file_close(&f);

	/* Windows-1251 comes out as UTF-8. */
	file_open(&f, "cp.txt", cp1251_text, strlen(cp1251_text), TV_CP1251, 40);
	p = tv_line(&f.t, 0, line);
	CHECK_STR(line, "Привет, мир");
	tv_line(&f.t, p, line);
	CHECK_STR(line, "Ёлка № 5");
	file_close(&f);

	/* UTF-16 with its BOM: the text starts after it. */
	const char u16[] = "\xff\xfeH\0i\0\n\0\x01\x04!\0";
	file_open(&f, "u16.txt", u16, sizeof(u16) - 1, TV_UTF16LE, 40);
	CHECK_EQ(f.t.start, 2);
	p = tv_line(&f.t, f.t.start, line);
	CHECK_STR(line, "Hi");
	CHECK_EQ(p, 8);
	tv_line(&f.t, p, line);
	CHECK_STR(line, "Ё!");
	CHECK_EQ(tv_back(&f.t, p, 1), 2);
	file_close(&f);
}

/* Builds n bytes of text in enc: words of Latin and Cyrillic, line ends of each kind, tabs, and
   lines far longer than TV_BLOCK. */
static size_t make_text(uint8_t *out, size_t n, enum tv_enc enc) {
	static const char *const words[] = {"lorem", "ipsum", "Ж", "дом", "WW", "a", "\t", "x"};
	size_t o = 0;
	if (enc == TV_UTF16LE) {
		out[o++] = 0xFF;
		out[o++] = 0xFE;
	} else if (enc == TV_UTF16BE) {
		out[o++] = 0xFE;
		out[o++] = 0xFF;
	}
	unsigned seed = 12345, i = 0;
	while (o + 16 < n) {
		seed = seed * 1103515245u + 12345u;
		unsigned r = seed >> 16;
		const char *w;
		/* Every so often a stretch without line ends far past a block. */
		bool long_stretch = (i / 2500) % 3 == 1;
		if (!long_stretch && r % 13 == 0)
			w = r % 3 == 0 ? "\r\n" : r % 3 == 1 ? "\n" : "\r";
		else if (r % 11 == 0)
			w = " ";
		else
			w = words[r % 8];
		i++;
		for (const uint8_t *p = (const uint8_t *)w; *p;) {
			uint32_t cp;
			unsigned k = tv_decode(TV_UTF8, p, strlen((const char *)p), &cp);
			p += k;
			if (enc == TV_UTF8) {
				memcpy(out + o, p - k, k);
				o += k;
			} else if (enc == TV_CP1251) {
				out[o++] = cp < 0x80     ? (uint8_t)cp
				           : cp == 0x401 ? 0xA8
				                         : (uint8_t)(cp - 0x410 + 0xC0);
			} else {
				out[o++] = (uint8_t)(enc == TV_UTF16LE ? cp : cp >> 8);
				out[o++] = (uint8_t)(enc == TV_UTF16LE ? cp >> 8 : cp);
			}
		}
		if (r % 7 == 0 && !long_stretch && !(enc == TV_UTF16LE || enc == TV_UTF16BE)) {
			/* Some spaces too, so wraps happen at words. */
			out[o++] = ' ';
		}
	}
	return o;
}

static void test_consistent(enum tv_enc enc, int width) {
	enum {
		N = 24000
	};
	uint8_t *buf = malloc(N);
	size_t n = make_text(buf, N, enc);
	struct file f;
	char name[64];
	snprintf(name, sizeof(name), "long-%d-%d.txt", enc, width);
	file_open(&f, name, buf, n, enc, width);
	uint64_t *starts = malloc(sizeof(uint64_t) * N);
	unsigned count = 0;
	char line[TV_LINE];
	for (uint64_t p = f.t.start; p < n; count++) {
		starts[count] = p;
		uint64_t next = tv_line(&f.t, p, line);
		CHECK(next > p);
		if (next <= p)
			break;
		p = next;
	}
	CHECK(count > 100);
	/* Some line ends at an anchor with no line end in the text: the long stretches. */
	unsigned anchored = 0;
	for (unsigned i = 1; i < count; i++) {
		uint8_t before = buf[starts[i] - 1];
		anchored += starts[i] % TV_BLOCK < 4 && before != '\n' && before != '\r' && before != 0;
	}
	CHECK(width == 40 ? anchored > 0 : true);
	/* Backwards one line at a time gives the same starts, and so does any jump back. */
	uint64_t p = n;
	for (unsigned i = count; i-- > 0;) {
		p = tv_back(&f.t, p, 1);
		if (p != starts[i]) {
			fprintf(stderr, "enc %d width %d: back from line %u gives %llu, expected %llu\n", enc,
			        width, i + 1, (unsigned long long)p, (unsigned long long)starts[i]);
			failures++;
			break;
		}
	}
	for (unsigned i = 0; i < count; i += 37) {
		unsigned k = 1 + i % 23;
		CHECK_EQ(tv_back(&f.t, starts[i], k), starts[i >= k ? i - k : 0]);
		uint64_t end = i + 1 < count ? starts[i + 1] : n;
		CHECK_EQ(tv_line_of(&f.t, starts[i]), starts[i]);
		CHECK_EQ(tv_line_of(&f.t, end - 1), starts[i]);
		CHECK_EQ(tv_line_of(&f.t, (starts[i] + end) / 2), starts[i]);
	}
	CHECK_EQ(tv_line_of(&f.t, n), starts[count - 1]);
	/* The window was reloaded, never the whole file. */
	CHECK(f.win.len <= TV_WIN);
	file_close(&f);
	free(starts);
	free(buf);
}

/* Lines that end well within TV_BLOCK are never cut at an anchor, going forward or back. */
static void test_no_cut(void) {
	enum {
		LINES = 600
	};
	static char text[LINES * 60];
	size_t n = 0;
	for (int i = 0; i < LINES; i++)
		n += (size_t)snprintf(
		        text + n, sizeof(text) - n, "%05d Журнал: a line of some length\n", i);
	struct file f;
	file_open(&f, "short.txt", text, n, TV_UTF8, 1000);
	char line[TV_LINE];
	unsigned count = 0;
	uint64_t p = 0;
	while (p < n) {
		CHECK(p == 0 || text[p - 1] == '\n');
		p = tv_line(&f.t, p, line);
		count++;
	}
	CHECK_EQ(count, LINES);
	CHECK_EQ(tv_back(&f.t, n, 1), n - strlen(line) - 1);
	for (uint64_t q = n; q > 0; count--) {
		q = tv_back(&f.t, q, 1);
		CHECK(q == 0 || text[q - 1] == '\n');
	}
	CHECK_EQ(count, 0);
	file_close(&f);
}

static void test_nowrap(void) {
	struct file f;
	char line[TV_LINE];
	const char *s = "0123456789 abcdefghij\n\tx\nend";
	file_open(&f, "nowrap.txt", s, strlen(s), TV_UTF8, 10);
	f.t.nowrap = true;
	uint64_t p = tv_line(&f.t, 0, line);
	CHECK_STR(line, "0123456789");
	CHECK_EQ(p, 22);
	CHECK_EQ(f.t.line_w, 21);
	f.t.skip = 8;
	tv_line(&f.t, 0, line);
	CHECK_STR(line, "89 abcdefg");
	f.t.skip = 18;
	tv_line(&f.t, 0, line);
	CHECK_STR(line, "hij");
	f.t.skip = 2; /* into the tab */
	uint64_t q = tv_line(&f.t, p, line);
	CHECK_STR(line, "  x");
	f.t.skip = 50;
	CHECK_EQ(tv_line(&f.t, q, line), strlen(s));
	CHECK_STR(line, "");
	CHECK_EQ(tv_back(&f.t, q, 1), p);
	CHECK_EQ(tv_back(&f.t, q, 2), 0);
	CHECK_EQ(tv_line_of(&f.t, 15), 0);
	file_close(&f);

	/* Going back finds the lines that going forward gave, also past TV_BLOCK. */
	static uint8_t text[60000];
	static uint64_t starts[60000];
	for (int e = TV_UTF8; e <= TV_UTF16BE; e++) {
		size_t n = make_text(text, sizeof(text), (enum tv_enc)e), lines = 0;
		file_open(&f, "nowrap2.txt", text, n, (enum tv_enc)e, 40);
		f.t.nowrap = true;
		for (uint64_t at = f.t.start; at < n; at = tv_line(&f.t, at, line))
			starts[lines++] = at;
		CHECK(lines > 20);
		for (size_t i = 1; i < lines; i++) {
			CHECK_EQ(tv_back(&f.t, starts[i], 1), starts[i - 1]);
			CHECK_EQ(tv_line_of(&f.t, starts[i]), starts[i]);
		}
		file_close(&f);
	}
}

static void test_hex(void) {
	struct tv_hex h;
	/* The S75: 24 cells; the EL71: 32. */
	tv_hex_layout(&h, 100, 24);
	CHECK_EQ(h.digits, 4);
	CHECK_EQ(h.bytes, 4);
	CHECK_EQ(tv_hex_cells(&h), 21);
	tv_hex_layout(&h, 3u << 20, 32);
	CHECK_EQ(h.digits, 6);
	CHECK_EQ(h.bytes, 4);
	tv_hex_layout(&h, 3u << 20, 39);
	CHECK_EQ(h.bytes, 8);
	tv_hex_layout(&h, 0x100000000ull, 80);
	CHECK_EQ(h.digits, 8);
	CHECK_EQ(h.bytes, 16);
	tv_hex_layout(&h, 70000, 5);
	CHECK_EQ(h.bytes, 1);

	char offs[17], hex[49], chars[18];
	tv_hex_layout(&h, 100, 24);
	tv_hex_row(&h, 0x10, (const uint8_t *)"Hel\x01", 4, offs, hex, chars);
	CHECK_STR(offs, "0010");
	CHECK_STR(hex, " 48 65 6c 01");
	CHECK_STR(chars, " Hel.");
	tv_hex_row(&h, 0xabc, (const uint8_t *)"\xff~", 2, offs, hex, chars);
	CHECK_STR(offs, "0abc");
	CHECK_STR(hex, " ff 7e      ");
	CHECK_STR(chars, " .~  ");
}

static void test_encode(void) {
	uint8_t out[4];
	for (int enc = TV_UTF8; enc <= TV_UTF16BE; enc++) {
		for (uint32_t cp = 0; cp <= 0x10ffff; cp += (cp < 0x500 ? 1 : 113)) {
			size_t len = tv_encode(enc, cp, out);
			if (!len) {
				CHECK(enc == TV_CP1251 || (cp >= 0xd800 && cp <= 0xdfff));
				continue;
			}
			uint32_t decoded;
			CHECK(tv_decode(enc, out, len, &decoded) == len);
			CHECK(decoded == cp);
		}
	}
	CHECK(tv_encode(TV_CP1251, 0x401, out) == 1 && out[0] == 0xa8);
	CHECK(!tv_encode(TV_CP1251, 0x1f604, out));
	CHECK(!tv_encode(TV_UTF8, 0x110000, out));
}

int main(int argc, char **argv) {
	if (argc != 2) {
		fprintf(stderr, "usage: test_tv WORKDIR\n");
		return 2;
	}
	snprintf(work, sizeof(work), "%s", argv[1]);
	mkdir(work, 0755);
	test_detect();
	test_decode();
	test_encode();
	test_wrap();
	static const int widths[] = {5, 13, 40};
	for (int e = TV_UTF8; e <= TV_UTF16BE; e++)
		for (unsigned w = 0; w < 3; w++)
			test_consistent((enum tv_enc)e, widths[w]);
	test_no_cut();
	test_nowrap();
	test_hex();
	if (failures) {
		fprintf(stderr, "test_tv: %d failures\n", failures);
		return 1;
	}
	printf("test_tv: ok\n");
	return 0;
}
