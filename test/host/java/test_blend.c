/* SPDX-License-Identifier: MIT */
#include "gfx.h"
#include <stdio.h>

static int check_fill(void) {
	for (int n = 1; n <= 16; n++) {
		int32_t dst[18 * 4] = {0};
		gfx_fill(dst, 18, 1, 1, n + 1, 3, 0xffaa55c0u);
		for (int i = 0; i < 18 * 4; i++) {
			int x = i % 18, y = i / 18;
			uint32_t want = x >= 1 && x <= n && y >= 1 && y < 3 ? 0xffaa55c0u : 0;
			if ((uint32_t)dst[i] != want)
				return 1;
		}
	}
	return 0;
}

static int check_opaque(void) {
	int32_t src[16], dst[16];
	for (unsigned i = 0; i < 16; i++)
		src[i] = (int32_t)((i * 15) << 24 | i);
	for (unsigned n = 1; n < 15; n++) {
		for (int i = 0; i < 16; i++)
			dst[i] = 0;
		gfx_blit(dst, 16, 1, 0, n + 1, 1, src, 0, 1, 16, false);
		for (unsigned i = 0; i < 16; i++) {
			uint32_t want = i && i <= n ? 0xff000000u | (i - 1) : 0;
			if ((uint32_t)dst[i] != want)
				return 1;
		}
	}
	/* With one pixel of overlap the first value propagates through the row. */
	gfx_blit(src, 16, 1, 0, 16, 1, src, 0, 1, 16, false);
	for (int i = 1; i < 16; i++)
		if ((uint32_t)src[i] != 0xff000000u)
			return 1;
	return 0;
}

static int check_indexed(void) {
	const int32_t palette[] = {0x10203, 0xabcdef, 0x40506};
	const uint8_t trns[] = {0, 127};
	for (int depth = 1; depth <= 8; depth *= 2) {
		uint8_t raw[18] = {0};
		int32_t pixels[34] = {0};
		int mask = (1 << depth) - 1;
		for (int i = 0; i < 17; i++) {
			int bit = i * depth;
			raw[1 + bit / 8] |= (i & mask) << (8 - depth - bit % 8);
		}
		size_t pos = 0;
		int flags = gfx_png_pass(raw, sizeof(raw), &pos, pixels, 34, 1, 17, 1, 0, 2, 1,
		        depth, 3, palette, 3, trns, 2, false, 0);
		if (flags != 3 || pos != 1 + (size_t)(17 * depth + 7) / 8)
			return 1;
		for (int i = 0; i < 17; i++) {
			int idx = i & mask;
			uint32_t a = idx < 2 ? trns[idx] : 255;
			uint32_t want = a << 24 | (idx < 3 ? (uint32_t)palette[idx] : 0);
			if (pixels[2 * i] || (uint32_t)pixels[2 * i + 1] != want)
				return 1;
		}
	}
	return 0;
}

static int check_mask(void) {
	/* Two passes, the first masked, the second translucent. */
	uint8_t raw[] = {0, 1, 2, 3, 0, 4, 5, 6, 255, 0, 7, 8, 9, 128, 10, 11, 12, 255};
	int32_t pixels[4] = {0}, dst[] = {1, 2, 3, 4};
	size_t pos = 0;
	int first = gfx_png_pass(raw, sizeof(raw), &pos, pixels, 4, 1, 2, 0, 0, 2, 1, 8, 6,
	        NULL, 0, NULL, 0, false, 0);
	int second = gfx_png_pass(raw, sizeof(raw), &pos, pixels, 4, 1, 2, 1, 0, 2, 1, 8, 6,
	        NULL, 0, NULL, 0, false, 0);
	if (first != 1 || (first | second) != 3 || pos != sizeof(raw))
		return 1;
	gfx_blit(dst, 4, 1, 0, 3, 1, pixels, 2, -2, 4, GFX_MASKED);
	return dst[0] != 1 || (uint32_t)dst[1] != 0xff040506u || dst[2] != 3 || dst[3] != 4;
}

int main(void) {
	if (check_indexed())
		return 1;
	if (check_mask()) {
		fprintf(stderr, "PNG mask mismatch\n");
		return 1;
	}
	if (check_fill()) {
		fprintf(stderr, "opaque fill mismatch\n");
		return 1;
	}
	if (check_opaque()) {
		fprintf(stderr, "opaque blit mismatch\n");
		return 1;
	}
	int32_t src[256], dst[256];
	for (unsigned a = 0; a < 256; a++) {
		for (unsigned s = 0; s < 256; s++) {
			for (unsigned d = 0; d < 256; d++) {
				src[d] = (int32_t)(a << 24 | s << 16 | (255 - s) << 8 | d);
				dst[d] = (int32_t)(0xff000000u | d << 16 | (255 - d) << 8 | s);
			}
			gfx_blit(dst, 256, 0, 0, 256, 1, src, 0, 1, 256, true);
			for (unsigned d = 0; d < 256; d++) {
				unsigned r = (s * a + d * (255 - a)) / 255;
				unsigned g = ((255 - s) * a + (255 - d) * (255 - a)) / 255;
				unsigned b = (d * a + s * (255 - a)) / 255;
				if ((uint32_t)dst[d] != (0xff000000u | r << 16 | g << 8 | b)) {
					fprintf(stderr, "blend mismatch a=%u s=%u d=%u\n", a, s, d);
					return 1;
				}
			}
		}
	}
	return 0;
}
