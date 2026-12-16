/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "../lib/check.h"

int main(void) {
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
