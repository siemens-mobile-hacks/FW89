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
/* Bad pages listed one per line (about 1 s at 115200 baud); beyond this a summary line. */
#define LIST_MAX    128u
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
	uint32_t covered, pages, copies, size, end;
	const uint8_t *copy[2];
	int use; /* the copy whose CRC holds, or -1: a page passes if either copy's entry matches */
};

static uint32_t page_len(const struct table *t, uint32_t k) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT;

	return t->covered - start < IMGCHECK_PAGE ? t->covered - start : IMGCHECK_PAGE;
}

static uint32_t want_crc(const struct table *t, uint32_t c, uint32_t k) {
	return rd32(t->copy[c] + 4 * k);
}

static uint16_t want_block(const struct table *t, uint32_t c, uint32_t k, uint32_t b) {
	return rd16(t->copy[c] + 4 * t->pages + 2 * (k * IMGCHECK_BLOCKS + b));
}

static uint32_t first_copy(const struct table *t) {
	return t->use > 0 ? (uint32_t)t->use : 0;
}

static bool page_ok(const struct table *t, uint32_t k, uint32_t crc) {
	if (t->use >= 0)
		return crc == want_crc(t, (uint32_t)t->use, k);
	for (uint32_t c = 0; c < t->copies; c++)
		if (crc == want_crc(t, c, k))
			return true;
	return false;
}

static bool block_ok(const struct table *t, uint32_t k, uint32_t b, uint16_t check) {
	if (t->use >= 0)
		return check == want_block(t, (uint32_t)t->use, k, b);
	for (uint32_t c = 0; c < t->copies; c++)
		if (check == want_block(t, c, k, b))
			return true;
	return false;
}

/* NULL when the descriptor is good, else what is wrong with it. */
static const char *read_desc(const uint8_t *img, uint32_t image_max, struct table *t) {
	const uint8_t *d = img + IMGCHECK_DESC;

	if (rd32(d) != IMGCHECK_MAGIC)
		return "descriptor magic";
	t->covered = rd32(d + 4);
	t->pages = rd32(d + 8);
	if (d[12] != IMGCHECK_PAGE_SHIFT || d[13] != IMGCHECK_BLOCK_SHIFT)
		return "descriptor shifts";
	t->copies = rd16(d + 14);
	if (t->copies == 0)
		t->copies = 1;
	else if (t->copies != 2)
		return "descriptor copies";
	if (t->covered < 0x100 || (t->covered & 3) || t->covered > image_max)
		return "table offset";
	if (t->pages != (t->covered + IMGCHECK_PAGE - 1) >> IMGCHECK_PAGE_SHIFT)
		return "page count";
	t->size = t->pages * (4 + 2 * IMGCHECK_BLOCKS) + 4;
	t->end = t->covered + t->copies * t->size;
	if (t->end > image_max || t->end < t->covered)
		return "table end";
	if (rd32(img + 0x5C) != t->end)
		return "image size";
	t->copy[0] = img + t->covered;
	t->copy[1] = t->copy[0] + t->size;
	return NULL;
}

static bool all_bytes(const uint8_t *p, uint32_t n, uint8_t v) {
	while (n--)
		if (*p++ != v)
			return false;
	return true;
}

static uint32_t page_crc(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                         uint32_t k) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT;

	return range_crc(c, img, start, start + page_len(t, k));
}

/* Bit b set: block b of page k differs. */
static uint32_t bad_blocks(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                           uint32_t k) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k), bad = 0;

	for (uint32_t b = 0; b * IMGCHECK_BLOCK < len; b++) {
		uint32_t s = start + b * IMGCHECK_BLOCK;
		uint32_t e = s + IMGCHECK_BLOCK < start + len ? s + IMGCHECK_BLOCK : start + len;

		if (!block_ok(t, k, b, (uint16_t)range_crc(c, img, s, e)))
			bad |= 1u << b;
	}
	return bad;
}

/* Whether every byte of the page's bad blocks is v. */
static bool blocks_all(const uint8_t *img, const struct table *t, uint32_t k, uint32_t bad,
                       uint8_t v) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k);

	for (uint32_t b = 0; b < IMGCHECK_BLOCKS; b++) {
		uint32_t s = b * IMGCHECK_BLOCK;

		if ((bad & (1u << b)) && s < len &&
		    !all_bytes(img + start + s, len - s < IMGCHECK_BLOCK ? len - s : IMGCHECK_BLOCK, v))
			return false;
	}
	return true;
}

static void dump_block(const uint8_t *img, const struct table *t, const struct imgcheck_io *io,
                       char which, uint32_t k, uint32_t b) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k);
	uint32_t s = start + b * IMGCHECK_BLOCK, e = s + IMGCHECK_BLOCK;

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

/*
 * One line for bad page k: its source page in SDRAM (when the loader left its list), the bad
 * blocks as a mask (bit b = block b at +b*256) and what they hold. Returns true when they hold
 * data that is neither zeros, 0xFF nor another page of the image.
 */
static bool page_line(const uint8_t *img, const struct table *t, const struct imgcheck_io *io,
                      char which, uint32_t k, uint32_t crc, uint32_t bad) {
	uint32_t start = k << IMGCHECK_PAGE_SHIFT, len = page_len(t, k);
	uint32_t whole = len == IMGCHECK_PAGE ? 0xFFFFu : (1u << ((len + IMGCHECK_BLOCK - 1) >>
	                                                          IMGCHECK_BLOCK_SHIFT)) - 1;
	bool data = false;

	head(io, which);
	puts_(io, "page +");
	hex(io, start, 8);
	puts_(io, " crc ");
	hex(io, crc, 8);
	puts_(io, " want ");
	hex(io, want_crc(t, first_copy(t), k), 8);
	if (io->src && k < io->src_pages) {
		puts_(io, " from ");
		hex(io, io->src[k], 8);
	}
	puts_(io, ": blocks ");
	hex(io, bad, 4);
	io->putc(' ');
	if (!bad) {
		puts_(io, "none (the page's CRC alone differs)");
	} else if (blocks_all(img, t, k, bad, 0x00)) {
		puts_(io, "zeros");
	} else if (blocks_all(img, t, k, bad, 0xFF)) {
		puts_(io, "all ff");
	} else {
		uint32_t j = t->pages;

		if (bad == whole)
			for (j = 0; j < t->pages; j++)
				if (j != k && want_crc(t, first_copy(t), j) == crc && page_len(t, j) == len)
					break;
		if (j < t->pages) {
			puts_(io, "a copy of page +");
			hex(io, j << IMGCHECK_PAGE_SHIFT, 8);
		} else {
			uint32_t first = 0, words = 0, sdram = 0, heap = 0;

			while (!(bad & (1u << first)))
				first++;
			for (uint32_t b = 0; b < IMGCHECK_BLOCKS; b++)
				for (uint32_t o = b * IMGCHECK_BLOCK;
				     (bad & (1u << b)) && o < (b + 1) * IMGCHECK_BLOCK && o + 4 <= len; o += 4) {
					uint32_t w = rd32(img + start + o);

					words++;
					sdram += (w >> 24) == 0xA8;
					heap += (w >> 25) == (0xAC >> 1);
				}
			puts_(io, "data");
			for (uint32_t o = first * IMGCHECK_BLOCK; o < first * IMGCHECK_BLOCK + 16; o += 4) {
				io->putc(' ');
				hex(io, rd32(img + start + o), 8);
			}
			puts_(io, ", of ");
			dec(io, words);
			puts_(io, " words ");
			dec(io, sdram);
			puts_(io, " a8xxxxxx, ");
			dec(io, heap);
			puts_(io, " ac/adxxxxxx");
			data = true;
		}
	}
	line_end(io);
	return data;
}

static void range_out(const struct imgcheck_io *io, char which, uint32_t *n, uint32_t from,
                      uint32_t to) {
	if (*n % 6 == 0) {
		if (*n)
			line_end(io);
		head(io, which);
		puts_(io, "bad pages:");
	}
	puts_(io, " +");
	hex(io, from << IMGCHECK_PAGE_SHIFT, 8);
	io->putc('-');
	hex(io, (to << IMGCHECK_PAGE_SHIFT) - 1, 8);
	(*n)++;
}

/*
 * The map: the bad pages as ranges, and how many bad 256-byte blocks lie at each offset inside a
 * 64 KiB window (the card patch reads the file in 64 KiB chunks, the card in 512-byte sectors).
 */
static void map(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                const struct imgcheck_io *io, char which) {
	uint16_t hist[256];
	uint32_t n = 0, from = 0;
	bool open = false;

	/* The bare payload has no memset, which an initialiser would call. */
	for (unsigned i = 0; i < 256; i++)
		hist[i] = 0;

	for (uint32_t k = 0; k <= t->pages; k++) {
		bool bad = false;

		if (k < t->pages) {
			bad = !page_ok(t, k, page_crc(img, t, c, k));
			if (bad) {
				uint32_t m = bad_blocks(img, t, c, k);

				for (uint32_t b = 0; b < IMGCHECK_BLOCKS; b++)
					if (m & (1u << b))
						hist[((k << 4) + b) & 0xFF]++;
			}
			if (io->poll)
				io->poll();
		}
		if (bad && !open) {
			from = k;
			open = true;
		} else if (!bad && open) {
			open = false;
			if (n < 48)
				range_out(io, which, &n, from, k);
			else
				n++;
		}
	}
	if (n > 48) {
		puts_(io, " and ");
		dec(io, n - 48);
		puts_(io, " more ranges");
	}
	line_end(io);

	head(io, which);
	puts_(io, "bad 256-byte blocks by offset in 64 KiB:");
	uint32_t shown = 0;

	for (uint32_t s = 0; s < 256;) {
		uint32_t e = s;

		if (!hist[s]) {
			s++;
			continue;
		}
		while (e + 1 < 256 && hist[e + 1] == hist[s])
			e++;
		if (shown++ == 8) {
			puts_(io, " ...");
			break;
		}
		puts_(io, " +");
		hex(io, s * IMGCHECK_BLOCK, 4);
		io->putc('-');
		hex(io, (e + 1) * IMGCHECK_BLOCK - 1, 4);
		io->putc(' ');
		dec(io, hist[s]);
		s = e + 1;
	}
	line_end(io);
}

static void report(const uint8_t *img, const struct table *t, const struct imgcheck_crc *c,
                   const struct imgcheck_io *io, char which) {
	uint32_t n = 0, last = 0, dumped = 0;

	map(img, t, c, io, which);
	for (uint32_t k = 0; k < t->pages; k++) {
		uint32_t crc = page_crc(img, t, c, k);

		if (io->poll)
			io->poll();
		if (page_ok(t, k, crc))
			continue;
		last = k;
		if (n++ >= LIST_MAX)
			continue;
		uint32_t bad = bad_blocks(img, t, c, k);

		if (page_line(img, t, io, which, k, crc, bad) && dumped < IMGCHECK_DETAIL) {
			uint32_t b = 0;

			while (!(bad & (1u << b)))
				b++;
			dump_block(img, t, io, which, k, b);
			dumped++;
		}
	}
	if (n > LIST_MAX) {
		head(io, which);
		dec(io, n - LIST_MAX);
		puts_(io, " more bad pages, the last +");
		hex(io, last << IMGCHECK_PAGE_SHIFT, 8);
		line_end(io);
	}
}

/* Where the two copies differ: image offsets in copy 1 and in copy 2. */
static void copies_differ(const struct table *t, const struct imgcheck_io *io, char which) {
	uint32_t n = 0;

	head(io, which);
	puts_(io, "table copies differ at (copy 1 / copy 2)");
	for (uint32_t o = 0; o + 4 <= t->size;) {
		if (rd32(t->copy[0] + o) == rd32(t->copy[1] + o)) {
			o += 4;
			continue;
		}
		uint32_t e = o;

		while (e + 4 < t->size && rd32(t->copy[0] + e + 4) != rd32(t->copy[1] + e + 4))
			e += 4;
		if (n++ == 8) {
			puts_(io, " ...");
			break;
		}
		puts_(io, " +");
		hex(io, t->covered + o, 8);
		io->putc('-');
		hex(io, t->covered + e + 3, 8);
		puts_(io, " / +");
		hex(io, t->covered + t->size + o, 8);
		o = e + 4;
	}
	if (!n)
		puts_(io, " no word");
	line_end(io);
}

static void table_crc_out(const struct imgcheck_io *io, const struct table *t, uint32_t c,
                          uint32_t got) {
	puts_(io, "+");
	hex(io, t->covered + c * t->size, 8);
	puts_(io, " crc ");
	hex(io, got, 8);
	puts_(io, " want ");
	hex(io, rd32(t->copy[c] + t->size - 4), 8);
}

/* Picks the copy to use and reports damaged copies; true when no copy can be trusted. */
static bool check_tables(const struct imgcheck_crc *c, const struct imgcheck_io *io, char which,
                         struct table *t) {
	uint32_t got[2];
	bool ok[2];

	for (uint32_t i = 0; i < t->copies; i++) {
		got[i] = imgcheck_crc32(c, 0, t->copy[i], t->size - 4);
		ok[i] = got[i] == rd32(t->copy[i] + t->size - 4);
	}
	t->use = ok[0] ? 0 : t->copies == 2 && ok[1] ? 1 : -1;
	if (t->copies == 1) {
		if (ok[0])
			return false;
		head(io, which);
		puts_(io, "FAIL: the page CRC table at +");
		hex(io, t->covered, 8);
		puts_(io, " is damaged (crc ");
		hex(io, got[0], 8);
		puts_(io, " want ");
		hex(io, rd32(t->copy[0] + t->size - 4), 8);
		puts_(io, "); its entries used anyway");
		line_end(io);
		return true;
	}
	if (ok[0] && ok[1])
		return false;
	head(io, which);
	if (t->use >= 0) {
		uint32_t bad = (uint32_t)!t->use;

		puts_(io, "table copy ");
		dec(io, bad + 1);
		puts_(io, " damaged: ");
		table_crc_out(io, t, bad, got[bad]);
		puts_(io, "; copy ");
		dec(io, (uint32_t)t->use + 1);
		puts_(io, " used");
	} else {
		puts_(io, "FAIL: both page CRC tables are damaged: ");
		table_crc_out(io, t, 0, got[0]);
		puts_(io, ", ");
		table_crc_out(io, t, 1, got[1]);
		puts_(io, "; a page passes if either copy's entry matches");
	}
	line_end(io);
	copies_differ(t, io, which);
	return t->use < 0;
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
	bool table_bad = check_tables(c, io, which, &t);
	uint32_t bad = 0;

	for (uint32_t k = 0; k < t.pages; k++) {
		if (!page_ok(&t, k, page_crc(image, &t, c, k)))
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
		puts_(io, table_bad ? "FAIL: 0 of " : "ok, ");
	}
	dec(io, t.pages);
	puts_(io, " pages (");
	dec(io, t.covered);
	puts_(io, " bytes) in ");
	dec(io, us);
	puts_(io, " us at ");
	dec(io, io->cpu_mhz);
	puts_(io, " MHz");
	if (bad || table_bad)
		puts_(io, " differ");
	line_end(io);
	if (bad)
		report(image, &t, c, io, which);
	return bad || table_bad ? IMGCHECK_BAD : IMGCHECK_OK;
}
