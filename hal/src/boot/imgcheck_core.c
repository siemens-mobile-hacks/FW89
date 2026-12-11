/* SPDX-License-Identifier: MIT */
/*
 * The RAM-boot image check (imgcheck.h, doc/ramboot.md "Image check"). Runs before .data and .bss
 * exist: no static variables, and only the image and the caller's tables are read.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "imgcheck.h"

#define POLY        0xEDB88320u
/* Bad pages listed one per line; beyond this a summary line. */
#define LIST_MAX    256u
#define DUMP_PER_LN 8u

void imgcheck_crc_init(struct imgcheck_crc *c) {
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t v = i;

		for (int k = 0; k < 8; k++)
			v = (v >> 1) ^ (POLY & -(v & 1));
		c->t[0][i] = v;
	}
	for (uint32_t i = 0; i < 256; i++)
		for (int k = 1; k < 4; k++)
			c->t[k][i] = (c->t[k - 1][i] >> 8) ^ c->t[0][c->t[k - 1][i] & 0xFF];
}

/*
 * Byte offsets into the tables, with the mask in a register: on ARMv5 each index is then one AND
 * with a shifted operand (6 MB at 26 MHz in check (a), doc/ramboot.md "Image check").
 */
#define T(tab, off) (*(const uint32_t *)((const uint8_t *)(tab) + (off)))

static inline __attribute__((always_inline)) uint32_t crc_word(const struct imgcheck_crc *c,
                                                               uint32_t crc, uint32_t w,
                                                               uint32_t m) {
	crc ^= w;
	return T(c->t[3], (crc << 2) & m) ^ T(c->t[2], (crc >> 6) & m) ^ T(c->t[1], (crc >> 14) & m) ^
	       T(c->t[0], (crc >> 22) & m);
}

static uint32_t index_mask(void) {
	uint32_t m = 0x3FC;

	__asm__("" : "+r"(m));
	return m;
}

uint32_t imgcheck_crc32(const struct imgcheck_crc *c, uint32_t crc, const uint8_t *p, uint32_t n) {
	const uint32_t m = index_mask();

	crc = ~crc;
	while (n && ((uintptr_t)p & 3)) {
		crc = (crc >> 8) ^ c->t[0][(crc ^ *p++) & 0xFF];
		n--;
	}
	const uint32_t *w = (const uint32_t *)p;
	for (; n >= 16; n -= 16, w += 4) {
		uint32_t w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];

		crc = crc_word(c, crc, w0, m);
		crc = crc_word(c, crc, w1, m);
		crc = crc_word(c, crc, w2, m);
		crc = crc_word(c, crc, w3, m);
	}
	for (; n >= 4; n -= 4)
		crc = crc_word(c, crc, *w++, m);
	p = (const uint8_t *)w;
	while (n--)
		crc = (crc >> 8) ^ c->t[0][(crc ^ *p++) & 0xFF];
	return ~crc;
}

static uint32_t crc_zeros(const struct imgcheck_crc *c, uint32_t crc, uint32_t n) {
	const uint32_t m = index_mask();

	crc = ~crc;
	for (; n >= 4; n -= 4)
		crc = crc_word(c, crc, 0, m);
	while (n--)
		crc = (crc >> 8) ^ c->t[0][crc & 0xFF];
	return ~crc;
}

/* CRC-32 of [start, end) of the image with the header's SHA-256 field read as zeros. */
static uint32_t range_crc(const struct imgcheck_crc *c, const uint8_t *img, uint32_t start,
                          uint32_t end) {
	uint32_t crc = 0;

	if (start < IMGCHECK_SHA_END && end > IMGCHECK_SHA_OFF) {
		uint32_t a = start > IMGCHECK_SHA_OFF ? start : IMGCHECK_SHA_OFF;
		uint32_t b = end < IMGCHECK_SHA_END ? end : IMGCHECK_SHA_END;

		crc = imgcheck_crc32(c, crc, img + start, a - start);
		crc = crc_zeros(c, crc, b - a);
		start = b;
	}
	return imgcheck_crc32(c, crc, img + start, end - start);
}

static uint32_t rd32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t rd16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

/* ---- output -------------------------------------------------------------------------------- */

static void puts_(const struct imgcheck_io *io, const char *s) {
	while (*s)
		io->putc(*s++);
}

static void hex(const struct imgcheck_io *io, uint32_t v, int digits) {
	for (int i = digits - 1; i >= 0; i--)
		io->putc("0123456789abcdef"[(v >> (4 * i)) & 0xF]);
}

static void dec(const struct imgcheck_io *io, uint32_t v) {
	char buf[10];
	int n = 0;

	do {
		buf[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n)
		io->putc(buf[--n]);
}

static void head(const struct imgcheck_io *io, char which) {
	puts_(io, "imgcheck: ");
	io->putc(which);
	io->putc(' ');
}

static void line_end(const struct imgcheck_io *io) {
	io->putc('\n');
	if (io->poll)
		io->poll();
}

/* ---- the check ----------------------------------------------------------------------------- */

struct table {
	uint32_t covered, pages, end;
	const uint8_t *crcs, *blocks;
};

static uint32_t page_len(const struct table *t, uint32_t k) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT;

	return t->covered - start < IMGCHECK_PAGE ? t->covered - start : IMGCHECK_PAGE;
}

/* NULL when the descriptor is good, else what is wrong with it. */
static const char *read_desc(const uint8_t *img, uint32_t image_max, struct table *t) {
	const uint8_t *d = img + IMGCHECK_DESC;

	if (rd32(d) != IMGCHECK_MAGIC)
		return "descriptor magic";
	t->covered = rd32(d + 4);
	t->pages = rd32(d + 8);
	if (d[12] != IMGCHECK_PAGE_SHIFT || d[13] != IMGCHECK_BLOCK_SHIFT || rd16(d + 14) != 0)
		return "descriptor shifts";
	if (t->covered < 0x100 || (t->covered & 3) || t->covered > image_max)
		return "table offset";
	if (t->pages != (t->covered + IMGCHECK_PAGE - 1) >> IMGCHECK_PAGE_SHIFT)
		return "page count";
	t->end = t->covered + t->pages * (4 + 2 * IMGCHECK_BLOCKS) + 4;
	if (t->end > image_max || t->end < t->covered)
		return "table end";
	if (rd32(img + 0x5C) != t->end)
		return "image size";
	t->crcs = img + t->covered;
	t->blocks = t->crcs + 4 * t->pages;
	return NULL;
}

static bool all_bytes(const uint8_t *p, uint32_t n, uint8_t v) {
	while (n--)
		if (*p++ != v)
			return false;
	return true;
}

/* Bit b set: block b of page k differs. */
static uint32_t bad_blocks(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                           uint32_t k) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k), bad = 0;

	for (uint32_t b = 0; b * IMGCHECK_BLOCK < len; b++) {
		uint32_t s = start + b * IMGCHECK_BLOCK;
		uint32_t e = s + IMGCHECK_BLOCK < start + len ? s + IMGCHECK_BLOCK : start + len;
		uint16_t want = rd16(t->blocks + 2 * (k * IMGCHECK_BLOCKS + b));

		if ((uint16_t)range_crc(c, img, s, e) != want)
			bad |= 1u << b;
	}
	return bad;
}

static void detail(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                   const struct imgcheck_io *io, char which, uint32_t k, uint32_t crc) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k);

	puts_(io, ": ");
	if (all_bytes(img + start, len, 0x00)) {
		puts_(io, "zeros");
	} else if (all_bytes(img + start, len, 0xFF)) {
		puts_(io, "all ff");
	} else {
		uint32_t j;

		for (j = 0; j < t->pages; j++)
			if (j != k && rd32(t->crcs + 4 * j) == crc && page_len(t, j) == len)
				break;
		if (j < t->pages) {
			puts_(io, "a copy of page +");
			hex(io, j << IMGCHECK_PAGE_SHIFT, 8);
		} else {
			puts_(io, "not a page of the image");
		}
	}
	uint32_t bad = bad_blocks(img, t, c, k), first = 32, n = 0;

	puts_(io, "; bad 256-byte blocks");
	for (uint32_t b = 0; b < IMGCHECK_BLOCKS; b++) {
		if (!(bad & (1u << b)) || (b > 0 && (bad & (1u << (b - 1)))))
			continue;
		uint32_t e = b;

		while (e + 1 < IMGCHECK_BLOCKS && (bad & (1u << (e + 1))))
			e++;
		puts_(io, n++ ? ", +" : " +");
		hex(io, b * IMGCHECK_BLOCK, 3);
		io->putc('-');
		hex(io, (e + 1) * IMGCHECK_BLOCK - 1, 3);
		if (first == 32)
			first = b;
	}
	if (!n)
		puts_(io, " none (the page's CRC alone differs)");
	line_end(io);
	if (first == 32)
		return;

	/* The first bad block's words: tools/ramboot/imgcrc.py explain finds the first differing
	   word against the image file. */
	uint32_t s = start + first * IMGCHECK_BLOCK, e = s + IMGCHECK_BLOCK;

	if (e > start + len)
		e = start + len;
	for (uint32_t a = s; a < e; a += 4 * DUMP_PER_LN) {
		head(io, which);
		io->putc('+');
		hex(io, a, 8);
		io->putc(':');
		for (uint32_t w = a; w < a + 4 * DUMP_PER_LN && w + 4 <= e; w += 4) {
			io->putc(' ');
			hex(io, rd32(img + w), 8);
		}
		line_end(io);
	}
}

static void report(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                   const struct imgcheck_io *io, char which) {
	uint32_t n = 0, last = 0;

	for (uint32_t k = 0; k < t->pages; k++) {
		uint32_t start = k << IMGCHECK_PAGE_SHIFT;
		uint32_t crc = range_crc(c, img, start, start + page_len(t, k));
		uint32_t want = rd32(t->crcs + 4 * k);

		if (io->poll)
			io->poll();
		if (crc == want)
			continue;
		last = k;
		if (n++ >= LIST_MAX)
			continue;
		head(io, which);
		puts_(io, "page +");
		hex(io, start, 8);
		puts_(io, " crc ");
		hex(io, crc, 8);
		puts_(io, " want ");
		hex(io, want, 8);
		if (n <= IMGCHECK_DETAIL)
			detail(img, t, c, io, which, k, crc);
		else
			line_end(io);
	}
	if (n > LIST_MAX) {
		head(io, which);
		dec(io, n - LIST_MAX);
		puts_(io, " more bad pages, the last +");
		hex(io, last << IMGCHECK_PAGE_SHIFT, 8);
		line_end(io);
	}
}

enum imgcheck_result imgcheck_run(const uint8_t *image, uint32_t image_max, char which,
                                  const struct imgcheck_crc *c, const struct imgcheck_io *io) {
	struct table t;
	const char *bad_desc = read_desc(image, image_max, &t);

	if (bad_desc) {
		if (all_bytes(image + IMGCHECK_DESC, sizeof(struct imgcheck_desc), 0xFF)) {
			head(io, which);
			puts_(io, "no page CRCs in this image: not checked");
			line_end(io);
			return IMGCHECK_NO_TABLE;
		}
		head(io, which);
		puts_(io, "FAIL: the header's page CRC descriptor is damaged (");
		puts_(io, bad_desc);
		puts_(io, "):");
		for (uint32_t o = IMGCHECK_DESC; o < IMGCHECK_DESC + 16; o += 4) {
			io->putc(' ');
			hex(io, rd32(image + o), 8);
		}
		line_end(io);
		return IMGCHECK_BAD;
	}

	uint32_t t0 = io->now_us();
	uint32_t table_crc = imgcheck_crc32(c, 0, t.crcs, t.end - 4 - t.covered);

	if (table_crc != rd32(image + t.end - 4)) {
		head(io, which);
		puts_(io, "FAIL: the page CRC table at +");
		hex(io, t.covered, 8);
		puts_(io, " is damaged (crc ");
		hex(io, table_crc, 8);
		puts_(io, " want ");
		hex(io, rd32(image + t.end - 4), 8);
		io->putc(')');
		line_end(io);
		return IMGCHECK_BAD;
	}

	uint32_t bad = 0;

	for (uint32_t k = 0; k < t.pages; k++) {
		uint32_t start = k << IMGCHECK_PAGE_SHIFT;

		if (range_crc(c, image, start, start + page_len(&t, k)) != rd32(t.crcs + 4 * k))
			bad++;
		if (io->poll)
			io->poll();
	}
	uint32_t us = io->now_us() - t0;

	head(io, which);
	if (bad) {
		puts_(io, "FAIL: ");
		dec(io, bad);
		puts_(io, " of ");
	} else {
		puts_(io, "ok, ");
	}
	dec(io, t.pages);
	puts_(io, " pages (");
	dec(io, t.covered);
	puts_(io, " bytes) in ");
	dec(io, us);
	puts_(io, " us at ");
	dec(io, io->cpu_mhz);
	puts_(io, " MHz");
	if (bad)
		puts_(io, " differ");
	line_end(io);
	if (!bad)
		return IMGCHECK_OK;
	report(image, &t, c, io, which);
	return IMGCHECK_BAD;
}
