/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "../lib/check.h"

int main(void) {
	/* A filter byte and one RGBA pixel in a zlib stream. */
	const uint8_t row[] = {0, 1, 2, 3, 4};
	uint8_t z[] = {0x78, 0x9c, 0x63, 0x60, 0x64, 0x62, 0x66, 1, 0, 0, 0x19, 0, 0x0b};
	uint8_t *raw = gfx_png_inflate(z, sizeof(z), sizeof(row));
	CHECK(raw && !memcmp(raw, row, sizeof(row)));
	free(raw);
	for (size_t n = 0; n < sizeof(z); n++)
		CHECK(!gfx_png_inflate(z, n, sizeof(row)));
	CHECK(!gfx_png_inflate(z, sizeof(z), sizeof(row) - 1));
	CHECK(!gfx_png_inflate(z, sizeof(z), sizeof(row) + 1));
	CHECK(!gfx_png_inflate(z, sizeof(z), 0));
	z[sizeof(z) - 1] ^= 1;
	raw = gfx_png_inflate(z, sizeof(z), sizeof(row));
	CHECK(raw && !memcmp(raw, row, sizeof(row)));
	free(raw);
	z[1] ^= 1;
	CHECK(!gfx_png_inflate(z, sizeof(z), sizeof(row)));
	z[1] ^= 1;
	z[2] = 7; /* Reserved DEFLATE block type. */
	CHECK(!gfx_png_inflate(z, sizeof(z), sizeof(row)));
	return check_result("java png inflate");
}
