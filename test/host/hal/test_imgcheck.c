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

static const struct imgcheck_io io = {cap_putc, cap_poll, cap_now, 26};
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

/* The page CRCs of the first `covered` bytes, as tools/ramboot/imgcrc.py add_table() writes them. */
static size_t build(uint8_t *img, uint32_t covered) {
	uint32_t pages = (covered + IMGCHECK_PAGE - 1) / IMGCHECK_PAGE;
	uint32_t end = covered + pages * (4 + 2 * IMGCHECK_BLOCKS) + 4;
	uint8_t *z = malloc(covered);

	memset(img + IMGCHECK_DESC, 0xFF, 16);
	wr32(img + IMGCHECK_DESC, IMGCHECK_MAGIC);
	wr32(img + IMGCHECK_DESC + 4, covered);
	wr32(img + IMGCHECK_DESC + 8, pages);
	img[IMGCHECK_DESC + 12] = IMGCHECK_PAGE_SHIFT;
	img[IMGCHECK_DESC + 13] = IMGCHECK_BLOCK_SHIFT;
	img[IMGCHECK_DESC + 14] = img[IMGCHECK_DESC + 15] = 0;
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
	wr32(img + end - 4, ref_crc(img + covered, end - 4 - covered));
	free(z);
	return end;
}

/* An image of `covered` bytes of pseudo-random code with a table; the SHA field holds junk. */
static uint8_t *make(uint32_t covered, size_t *size) {
	uint8_t *img = malloc(covered + 0x40000);
	uint32_t x = 0x12345678;

	for (uint32_t i = 0; i < covered; i++) {
		x = x * 1103515245 + 12345;
		img[i] = (uint8_t)(x >> 16);
	}
	memset(img + IMGCHECK_SHA_OFF, 0xA5, IMGCHECK_SHA_END - IMGCHECK_SHA_OFF);
	*size = build(img, covered);
	return img;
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
	CHECK(strstr(out, "imgcheck: a page +00005000 crc "), "%s", out);
	CHECK(strstr(out, ": zeros; bad 256-byte blocks +000-fff\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: a +00005000: 00000000 00000000 00000000 00000000 00000000 "
	                  "00000000 00000000 00000000\n"),
	      "%s", out);
	CHECK(strstr(out, "imgcheck: a +000050e0:"), "the block's 64 words: %s", out);
	CHECK(!strstr(out, "imgcheck: a +00005100:"), "only the first bad block: %s", out);
	free(img);
}

static void test_ff_and_copy(void) {
	size_t size;
	uint8_t *img = make(0x20000, &size);

	memset(img + 0x3000, 0xFF, IMGCHECK_PAGE);
	memcpy(img + 0x7000, img + 0x12000, IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "ff and copy");
	CHECK(strstr(out, "FAIL: 2 of 32 pages"), "%s", out);
	CHECK(strstr(out, ": all ff; bad 256-byte blocks +000-fff\n"), "%s", out);
	CHECK(strstr(out, ": a copy of page +00012000; bad 256-byte blocks +000-fff\n"), "%s", out);
	free(img);
}

static void test_partial(void) {
	size_t size;
	uint8_t *img = make(0x20000, &size);

	/* A 512-byte transfer at an unaligned address, as a DMA channel writes (128 words). */
	for (uint32_t a = 0xB620; a < 0xB620 + 512; a += 4)
		wr32(img + a, 0xDEAD0000 | (a & 0xFFFF));
	img[0x1E7F] ^= 0x10; /* one bit in another page */
	CHECK(run(img, 'b') == IMGCHECK_BAD, "partial");
	CHECK(strstr(out, "imgcheck: b page +0000b000 crc "), "%s", out);
	CHECK(strstr(out, ": not a page of the image; bad 256-byte blocks +600-8ff\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: b +0000b600:"), "%s", out);
	CHECK(strstr(out, "imgcheck: b +0000b620: deadb620 deadb624"), "the dump shows the write: %s", out);
	CHECK(strstr(out, ": not a page of the image; bad 256-byte blocks +e00-eff\n"), "%s", out);
	CHECK(strstr(out, "imgcheck: b +00001e00:"), "%s", out);
	free(img);
}

static void test_many(void) {
	size_t size;
	uint32_t pages = 300;
	uint8_t *img = make(pages * IMGCHECK_PAGE, &size);

	memset(img + IMGCHECK_PAGE, 0, (pages - 1) * IMGCHECK_PAGE);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "many");
	CHECK(strstr(out, "FAIL: 299 of 300 pages"), "%s", out);
	CHECK(strstr(out, "imgcheck: a page +00100000 crc "), "the 256th listed: %s", out);
	CHECK(!strstr(out, "imgcheck: a page +00101000 crc "), "not the 257th: %s", out);
	CHECK(strstr(out, "imgcheck: a 43 more bad pages, the last +0012b000\n"), "%s", out);
	size_t details = 0;
	for (const char *p = out; (p = strstr(p, "bad 256-byte blocks")); p++)
		details++;
	CHECK(details == IMGCHECK_DETAIL, "%zu pages in detail", details);
	free(img);
}

static void test_table_and_descriptor(void) {
	size_t size;
	uint8_t *img = make(0x8000, &size);

	img[size - 10] ^= 1;
	CHECK(run(img, 'a') == IMGCHECK_BAD, "table");
	CHECK(strstr(out, "imgcheck: a FAIL: the page CRC table at +00008000 is damaged (crc "), "%s",
	      out);
	img[size - 10] ^= 1;

	wr32(img + IMGCHECK_DESC + 8, 9);
	CHECK(run(img, 'a') == IMGCHECK_BAD, "page count");
	CHECK(strstr(out, "descriptor is damaged (page count): 43524349 00008000 00000009 0000080c\n"),
	      "%s", out);
	wr32(img + IMGCHECK_DESC + 8, 8);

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
	test_many();
	test_table_and_descriptor();
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
