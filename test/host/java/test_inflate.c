/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "../lib/check.h"

/* Raw zlib DEFLATE of "A", "B", "abcdef" repeated 2000 times, "C", "D",
 * with Z_SYNC_FLUSH between parts. Fixed blocks alternate with stored
 * separators, then a dynamic block replaces the tables before more fixed. */
static void mixed_blocks(void) {
	const uint8_t src[] = {
	        0x72, 0x04, 0x00, 0x00, 0x00, 0xff, 0xff,
	        0x72, 0x02, 0x00, 0x00, 0x00, 0xff, 0xff,
	        0xec, 0xc4, 0x37, 0x01, 0x00, 0x00, 0x08, 0x00, 0xa0, 0xac, 0xce, 0xfe,
	        0x11, 0x8c, 0xe1, 0x03, 0x07, 0x91, 0xd5, 0xb3, 0xb6, 0x6d, 0xdb, 0xb6,
	        0x6d, 0xdb, 0xb6, 0x6d, 0xdb, 0xb6, 0x6d, 0xdb, 0xb6, 0x6d, 0xdb, 0xb6,
	        0x6d, 0xff, 0x7e, 0x00, 0x00, 0x00, 0xff, 0xff,
	        0x72, 0x06, 0x00, 0x00, 0x00, 0xff, 0xff,
	        0x73, 0x01, 0x00,
	};
	uint8_t *raw = java_inflate(src, sizeof(src), 12004, JAVA_DEFLATE);
	CHECK(raw != NULL);
	if (raw) {
		CHECK(!memcmp(raw, "AB", 2));
		for (int i = 0; i < 2000; i++)
			CHECK(!memcmp(raw + 2 + i * 6, "abcdef", 6));
		CHECK(!memcmp(raw + 12002, "CD", 2));
		free(raw);
	}
	for (size_t n = 0; n < sizeof(src); n++)
		CHECK(!java_inflate(src, n, 12004, JAVA_DEFLATE));
}

/* A final fixed block covering the entire literal alphabet, including
 * both sides of the transition from eight to nine bits. Huffman codes
 * start with their most significant bit in the low bit of the stream. */
static void fixed_literals(void) {
	uint8_t src[272] = {3};
	unsigned bit = 3;
	for (unsigned c = 0; c < 256; c++) {
		unsigned code = c < 144 ? 48 + c : 400 + c - 144;
		for (int shift = c < 144 ? 7 : 8; shift >= 0; shift--, bit++)
			src[bit / 8] |= ((code >> shift) & 1) << (bit % 8);
	}
	bit += 7; /* End of block is seven zero bits. */
	uint8_t *raw = java_inflate(src, (bit + 7) / 8, 256, JAVA_DEFLATE);
	CHECK(raw != NULL);
	if (raw) {
		for (int i = 0; i < 256; i++)
			CHECK(raw[i] == i);
		free(raw);
	}
}

int main(void) {
	fixed_literals();
	mixed_blocks();
	/* A filter byte and one RGBA pixel in a zlib stream. */
	const uint8_t row[] = {0, 1, 2, 3, 4};
	uint8_t z[] = {0x78, 0x9c, 0x63, 0x60, 0x64, 0x62, 0x66, 1, 0, 0, 0x19, 0, 0x0b};
	uint8_t *raw = java_inflate(z, sizeof(z), sizeof(row), JAVA_IDAT);
	CHECK(raw && !memcmp(raw, row, sizeof(row)));
	free(raw);
	for (size_t n = 0; n < sizeof(z); n++)
		CHECK(!java_inflate(z, n, sizeof(row), JAVA_IDAT));
	CHECK(!java_inflate(z, sizeof(z), sizeof(row) - 1, JAVA_IDAT));
	CHECK(!java_inflate(z, sizeof(z), sizeof(row) + 1, JAVA_IDAT));
	CHECK(!java_inflate(z, sizeof(z), 0, JAVA_IDAT));
	/* A ZIP class entry has only the raw DEFLATE payload. */
	raw = java_inflate(z + 2, sizeof(z) - 6, sizeof(row), JAVA_DEFLATE);
	CHECK(raw && !memcmp(raw, row, sizeof(row)));
	free(raw);
	for (size_t n = 0; n < sizeof(z) - 6; n++)
		CHECK(!java_inflate(z + 2, n, sizeof(row), JAVA_DEFLATE));
	CHECK(!java_inflate(z + 2, sizeof(z) - 6, sizeof(row) - 1, JAVA_DEFLATE));
	z[sizeof(z) - 1] ^= 1;
	raw = java_inflate(z, sizeof(z), sizeof(row), JAVA_IDAT);
	CHECK(raw && !memcmp(raw, row, sizeof(row)));
	free(raw);
	z[1] ^= 1;
	CHECK(!java_inflate(z, sizeof(z), sizeof(row), JAVA_IDAT));
	z[1] ^= 1;
	z[2] = 7; /* Reserved DEFLATE block type. */
	CHECK(!java_inflate(z, sizeof(z), sizeof(row), JAVA_IDAT));
	return check_result("java inflate");
}
