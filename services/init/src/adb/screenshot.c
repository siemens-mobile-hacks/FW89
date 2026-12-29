// SPDX-License-Identifier: MIT
#include "adb.h"
#include <platform/logring.h>
#include <ui/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void be(uint8_t *b, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		b[i] = v >> (24 - 8 * i);
}
static bool put(const void *p, size_t n) {
	return !n || fwrite(p, 1, n, stdout) == n;
}
static bool chunk(const char *tag, const uint8_t *data, unsigned n) {
	uint8_t len[4], crc[4];
	be(len, n);
	be(crc, logring_crc32(logring_crc32(0, tag, 4), data, n));
	return put(len, 4) && put(tag, 4) && put(data, n) && put(crc, 4);
}
int adb_screenshot(void) {
	unsigned w, h;
	uint16_t *px = ui_adb_frame(&w, &h);
	if (!px)
		return 1;
	// One stored DEFLATE block per RGB row, in a single zlib stream across IDATs.
	uint8_t ihdr[13] = {0};
	be(ihdr, w);
	be(ihdr + 4, h);
	ihdr[8] = 8;
	ihdr[9] = 2;
	bool ok = put("\211PNG\r\n\032\n", 8) && chunk("IHDR", ihdr, 13);
	unsigned n = w * 3 + 1, a = 1, b = 0;
	uint8_t *row = malloc(n + 11);
	if (!row)
		ok = false;
	for (unsigned y = 0; ok && y < h; y++) {
		unsigned k = 0;
		if (!y) {
			row[k++] = 0x78;
			row[k++] = 1;
		}
		row[k++] = y == h - 1;
		row[k++] = n;
		row[k++] = n >> 8;
		row[k++] = ~n;
		row[k++] = (~n) >> 8;
		unsigned start = k;
		row[k++] = 0;
		for (unsigned x = 0; x < w; x++) {
			unsigned p = px[y * w + x];
			row[k++] = (p >> 11) * 255 / 31;
			row[k++] = ((p >> 5) & 63) * 255 / 63;
			row[k++] = (p & 31) * 255 / 31;
		}
		for (unsigned i = start; i < k; i++) {
			a = (a + row[i]) % 65521;
			b = (b + a) % 65521;
		}
		if (y == h - 1) {
			be(row + k, (b << 16) | a);
			k += 4;
		}
		ok = chunk("IDAT", row, k);
	}
	free(row);
	free(px);
	return ok && chunk("IEND", NULL, 0) ? 0 : 1;
}
