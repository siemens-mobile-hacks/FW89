/* SPDX-License-Identifier: MIT */
/*
 * hal/src/boot/imgcheck_core.c on the host: the CRC-32 against a bitwise reference at every
 * alignment and length, and imgcheck_run() on synthetic images with a table built here, one per
 * kind of damage (doc/ramboot.md "Image check").
 *
 *   test_imgcheck              the built-in cases
 *   test_imgcheck PAYLOAD      check a payload made by tools/ramboot/mkram.py (exit 0 ok, 1 bad,
 *                              2 no table) and print the report: test/host/tools/test_ramboot.py
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgcheck.h"

static int failures;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		if (!(cond)) {                                                                     \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                \
			printf(__VA_ARGS__);                                                       \
			printf("\n");                                                              \
			failures++;                                                                \
		}                                                                                  \
	} while (0)

static char out[1 << 20];
static size_t out_len;
static unsigned polls;
static uint32_t fake_us;

static void cap_putc(char c) {
	if (out_len + 1 < sizeof(out))
		out[out_len++] = c;
	out[out_len] = 0;
}

static void cap_poll(void) {
	polls++;
}

static uint32_t cap_now(void) {
	return fake_us += 1000;
}

static struct imgcheck_io io = {cap_putc, cap_poll, cap_now, 26, NULL, 0};
static struct imgcheck_crc tabs;

static uint32_t ref_crc(const uint8_t *p, size_t n) {
	uint32_t crc = 0xFFFFFFFF;

	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
	}
	return ~crc;
}

static void wr32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* The page CRCs of the first `covered` bytes, as tools/ramboot/imgcrc.py add_table() writes them
   (copies 0: one copy, as images before the second copy). */
static size_t build(uint8_t *img, uint32_t covered, uint32_t copies) {
	uint32_t pages = (covered + IMGCHECK_PAGE - 1) / IMGCHECK_PAGE;
	uint32_t size = pages * (4 + 2 * IMGCHECK_BLOCKS) + 4;
	uint32_t end = covered + (copies ? copies : 1) * size;
	uint8_t *z = malloc(covered);

	memset(img + IMGCHECK_DESC, 0xFF, 16);
	wr32(img + IMGCHECK_DESC, IMGCHECK_MAGIC);
	wr32(img + IMGCHECK_DESC + 4, covered);
	wr32(img + IMGCHECK_DESC + 8, pages);
	img[IMGCHECK_DESC + 12] = IMGCHECK_PAGE_SHIFT;
	img[IMGCHECK_DESC + 13] = IMGCHECK_BLOCK_SHIFT;
	img[IMGCHECK_DESC + 14] = (uint8_t)copies;
	img[IMGCHECK_DESC + 15] = 0;
	wr32(img + 0x5C, end);
	memcpy(z, img, covered);
	memset(z + IMGCHECK_SHA_OFF, 0, IMGCHECK_SHA_END - IMGCHECK_SHA_OFF);
	for (uint32_t k = 0; k < pages; k++) {
		uint32_t s = k * IMGCHECK_PAGE, len = covered - s < IMGCHECK_PAGE ? covered - s : IMGCHECK_PAGE;

		wr32(img + covered + 4 * k, ref_crc(z + s, len));
		for (uint32_t b = 0; b < IMGCHECK_BLOCKS; b++) {
			uint32_t bs = b * IMGCHECK_BLOCK;
			uint32_t v = bs < len ? ref_crc(z + s + bs, len - bs < IMGCHECK_BLOCK ? len - bs
			                                                                     : IMGCHECK_BLOCK)
			                      : 0xFFFF;
			uint8_t *p = img + covered + 4 * pages + 2 * (k * IMGCHECK_BLOCKS + b);

			p[0] = (uint8_t)v;
			p[1] = (uint8_t)(v >> 8);
		}
	}
	wr32(img + covered + size - 4, ref_crc(img + covered, size - 4));
	if (copies == 2)
		memcpy(img + covered + size, img + covered, size);
	free(z);
	return end;
}

/* An image of `covered` bytes of pseudo-random code with a table; the SHA field holds junk. */
static uint8_t *make_copies(uint32_t covered, size_t *size, uint32_t copies) {
	uint8_t *img = malloc(covered + 0x40000);
	uint32_t x = 0x12345678;

	for (uint32_t i = 0; i < covered; i++) {
		x = x * 1103515245 + 12345;
		img[i] = (uint8_t)(x >> 16);
	}
	memset(img + IMGCHECK_SHA_OFF, 0xA5, IMGCHECK_SHA_END - IMGCHECK_SHA_OFF);
	*size = build(img, covered, copies);
	return img;
}

static uint8_t *make(uint32_t covered, size_t *size) {
	return make_copies(covered, size, 2);
}

static enum imgcheck_result run(const uint8_t *img, char which) {
	out_len = 0;
	out[0] = 0;
	polls = 0;
	return imgcheck_run(img, 0x01000000, which, &tabs, &io);
}

static void test_crc(void) {
	uint8_t buf[300];

	CHECK(imgcheck_crc32(&tabs, 0, (const uint8_t *)"123456789", 9) == 0xCBF43926, "check value");
	for (size_t i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i * 7 + 3);
	for (size_t start = 0; start < 8; start++)
		for (size_t n = 0; start + n <= sizeof(buf); n += 1 + n / 7)
			CHECK(imgcheck_crc32(&tabs, 0, buf + start, (uint32_t)n) == ref_crc(buf + start, n),
			      "crc at +%zu len %zu", start, n);
	uint32_t part = imgcheck_crc32(&tabs, 0, buf, 37);
	CHECK(imgcheck_crc32(&tabs, part, buf + 37, 200) == ref_crc(buf, 237), "continued crc");
}

static void test_good(void) {
	size_t size;
	uint8_t *img = make(0x9000 + 0x124, &size); /* the last page short */

	CHECK(run(img, 'a') == IMGCHECK_OK, "good image: %s", out);
	CHECK(strstr(out, "imgcheck: a ok, 10 pages (37156 bytes) in 1000 us at 26 MHz\n"), "%s", out);
	CHECK(polls >= 10, "polled %u times", polls);
	memset(img + IMGCHECK_SHA_OFF, 0x5A, IMGCHECK_SHA_END - IMGCHECK_SHA_OFF);
	CHECK(run(img, 'b') == IMGCHECK_OK, "the SHA field isn't covered: %s", out);
	CHECK(strstr(out, "imgcheck: b ok"), "%s", out);
	free(img);
}

static void test_zero_page(void) {
	size_t size;
	uint8_t *img = make(0x20000, &size);

	memset(img + 0x5000, 0, IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "zeros");
	CHECK(strstr(out, "imgcheck: a FAIL: 1 of 32 pages (131072 bytes) in 1000 us at 26 MHz differ\n"),
	      "%s", out);
	CHECK(strstr(out, "imgcheck: a bad pages: +00005000-00005fff\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: a bad 256-byte blocks by offset in 64 KiB: +5000-5fff 1\n"), "%s",
	      out);
	CHECK(strstr(out, "imgcheck: a page +00005000 crc "), "%s", out);
	CHECK(strstr(out, ": blocks ffff zeros\n"), "%s", out);
	CHECK(!strstr(out, " from "), "no source list: %s", out);
	CHECK(!strstr(out, "imgcheck: a +00005000:"), "no dump of zeros: %s", out);
	free(img);
}

static void test_ff_and_copy(void) {
	size_t size;
	uint8_t *img = make(0x20000, &size);

	memset(img + 0x3000, 0xFF, IMGCHECK_PAGE);
	memcpy(img + 0x7000, img + 0x12000, IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "ff and copy");
	CHECK(strstr(out, "FAIL: 2 of 32 pages"), "%s", out);
	CHECK(strstr(out, "bad pages: +00003000-00003fff +00007000-00007fff\n"), "%s", out);
	CHECK(strstr(out, ": blocks ffff all ff\n"), "%s", out);
	CHECK(strstr(out, ": blocks ffff a copy of page +00012000\n"), "%s", out);
	free(img);
}

static void test_partial(void) {
	size_t size;
	uint8_t *img = make(0x20000, &size);

	/* A 512-byte transfer at an unaligned address, as a DMA channel writes (128 words). */
	for (uint32_t a = 0xB620; a < 0xB620 + 512; a += 4)
		wr32(img + a, 0xA8000000 | (a & 0xFFFF));
	img[0x1E7F] ^= 0x10; /* one bit in another page */
	CHECK(run(img, 'b') == IMGCHECK_BAD, "partial");
	CHECK(strstr(out, "imgcheck: b page +0000b000 crc "), "%s", out);
	CHECK(strstr(out, ": blocks 01c0 data "), "%s", out);
	CHECK(strstr(out, ", of 192 words 128 a8xxxxxx, "), "%s", out);
	CHECK(strstr(out, "imgcheck: b +0000b600:"), "%s", out);
	CHECK(strstr(out, "imgcheck: b +0000b620: a800b620 a800b624"), "the dump shows the write: %s",
	      out);
	CHECK(strstr(out, ": blocks 4000 data "), "%s", out);
	CHECK(strstr(out, "imgcheck: b +00001e00:"), "%s", out);
	CHECK(strstr(out, "64 KiB: +1e00-1eff 1 +b600-b8ff 1\n"), "%s", out);
	free(img);
}

/* The last 512-byte sector of every 64 KiB read lost: the card-boot patch's chunks read through
   Evgr's patch 10541 on an SDHC card (doc/hw/boot-handover.md fact 36). */
static void test_chunk_tails(void) {
	size_t size;
	uint8_t *img = make(0x34000, &size);
	uint32_t src[0x40];

	for (uint32_t a = 0xFE00; a < 0x34000; a += 0x10000)
		memset(img + a, 0, 0x200);
	for (uint32_t k = 0; k < 0x40; k++)
		src[k] = 0xA8100000 + 0x3000 * k;
	io.src = src;
	io.src_pages = 0x40;
	CHECK(run(img, 'a') == IMGCHECK_BAD, "chunk tails");
	io.src = NULL;
	io.src_pages = 0;
	CHECK(strstr(out, "imgcheck: a FAIL: 3 of 52 pages"), "%s", out);
	CHECK(strstr(out, "bad pages: +0000f000-0000ffff +0001f000-0001ffff +0002f000-0002ffff\n"),
	      "%s", out);
	CHECK(strstr(out, "64 KiB: +fe00-ffff 3\n"), "%s", out);
	CHECK(strstr(out, " from a812d000: blocks c000 zeros\n"), "%s", out);
	free(img);
}

static void test_many(void) {
	size_t size;
	uint32_t pages = 300;
	uint8_t *img = make(pages * IMGCHECK_PAGE, &size);

	memset(img + IMGCHECK_PAGE, 0, (pages - 1) * IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "many");
	CHECK(strstr(out, "FAIL: 299 of 300 pages"), "%s", out);
	CHECK(strstr(out, "bad pages: +00001000-0012bfff\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: a page +00080000 crc "), "the 128th listed: %s", out);
	CHECK(!strstr(out, "imgcheck: a page +00081000 crc "), "not the 129th: %s", out);
	CHECK(strstr(out, "imgcheck: a 171 more bad pages, the last +0012b000\n"), "%s", out);
	free(img);
}

static void test_table_copies(void) {
	size_t size;
	uint8_t *img = make(0x8000, &size);

	img[0x8000 + 20] ^= 1;
	CHECK(run(img, 'a') == IMGCHECK_OK, "copy 1 damaged: %s", out);
	CHECK(strstr(out, "imgcheck: a table copy 1 damaged: +00008000 crc "), "%s", out);
	CHECK(strstr(out, "; copy 2 used\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: a table copies differ at (copy 1 / copy 2) +00008014-00008017 / "
	                  "+00008138\n"),
	      "%s", out);
	CHECK(strstr(out, "imgcheck: a ok, 8 pages"), "%s", out);
	img[0x8000 + 20] ^= 1;

	img[size - 10] ^= 1;
	CHECK(run(img, 'a') == IMGCHECK_OK, "copy 2 damaged: %s", out);
	CHECK(strstr(out, "table copy 2 damaged: +"), "%s", out);
	CHECK(strstr(out, "; copy 1 used\n"), "%s", out);

	img[0x8000 + 4] ^= 1; /* page 1's entry in copy 1 */
	memset(img + 0x2000, 0, IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "both damaged");
	CHECK(strstr(out, "FAIL: both page CRC tables are damaged: +00008000 crc "), "%s", out);
	CHECK(strstr(out, "a page passes if either copy's entry matches\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: a FAIL: 1 of 8 pages"), "page 1 passes by copy 2: %s", out);
	CHECK(strstr(out, "imgcheck: a page +00002000 crc "), "%s", out);
	free(img);

	img = make_copies(0x8000, &size, 0);
	CHECK(run(img, 'a') == IMGCHECK_OK, "one copy: %s", out);
	img[size - 10] ^= 1;
	CHECK(run(img, 'a') == IMGCHECK_BAD, "one copy damaged");
	CHECK(strstr(out, "imgcheck: a FAIL: the page CRC table at +00008000 is damaged (crc "), "%s",
	      out);
	CHECK(strstr(out, "imgcheck: a FAIL: 0 of 8 pages"), "pages checked anyway: %s", out);
	free(img);
}

static void test_descriptor(void) {
	size_t size;
	uint8_t *img = make(0x8000, &size);

	wr32(img + IMGCHECK_DESC + 8, 9);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "page count");
	CHECK(strstr(out, "descriptor is damaged (page count): 43524349 00008000 00000009 0002080c\n"),
	      "%s", out);
	wr32(img + IMGCHECK_DESC + 8, 8);

	img[IMGCHECK_DESC + 14] = 3;
	CHECK(run(img, 'a') == IMGCHECK_BAD, "copies");
	CHECK(strstr(out, "(descriptor copies)"), "%s", out);
	img[IMGCHECK_DESC + 14] = 2;

	wr32(img + 0x5C, (uint32_t)size + 4);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "size");
	CHECK(strstr(out, "(image size)"), "%s", out);
	wr32(img + 0x5C, (uint32_t)size);

	wr32(img + IMGCHECK_DESC + 4, 0x02000000);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "offset");
	CHECK(strstr(out, "(table offset)"), "%s", out);

	memset(img + IMGCHECK_DESC, 0, 16);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "zeroed descriptor");
	CHECK(strstr(out, "(descriptor magic)"), "%s", out);

	memset(img + IMGCHECK_DESC, 0xFF, 16);
	CHECK(run(img, 'a') == IMGCHECK_NO_TABLE, "erased descriptor");
	CHECK(!strcmp(out, "imgcheck: a no page CRCs in this image: not checked\n"), "%s", out);
	free(img);
}

static int check_file(const char *path) {
	FILE *f = fopen(path, "rb");

	if (!f) {
		perror(path);
		return 3;
	}
	uint8_t *img = malloc(0x01000000);
	size_t n = fread(img, 1, 0x01000000, f);

	fclose(f);
	(void)n;
	enum imgcheck_result r = run(img, 'a');

	fputs(out, stdout);
	free(img);
	return r == IMGCHECK_OK ? 0 : r == IMGCHECK_BAD ? 1 : 2;
}

int main(int argc, char **argv) {
	imgcheck_crc_init(&tabs);
	if (argc == 2)
		return check_file(argv[1]);
	test_crc();
	test_good();
	test_zero_page();
	test_ff_and_copy();
	test_partial();
	test_chunk_tails();
	test_many();
	test_table_copies();
	test_descriptor();
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
