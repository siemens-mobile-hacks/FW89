/* SPDX-License-Identifier: MIT */
#include "gfx.h"
#include <stdio.h>
#include <string.h>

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

/* Compare every packed value with the channel expansion in NokiaGraphics. */
static int check_packed(void) {
	const int formats[] = {444, 4444, 555, 1555, 565};
	for (unsigned f = 0; f < sizeof(formats) / sizeof(*formats); f++) {
		int fmt = formats[f];
		for (unsigned x = 0; x < 65536; x++) {
			uint16_t v = (uint16_t)x;
			int32_t dst = 0x70405060;
			if (!gfx_blit16(&dst, 1, 0, 0, 1, 1, &v, 0, 1, 1, fmt))
				return 1;
			unsigned a = fmt == 4444 ? (x >> 12) * 17 : fmt == 1555 ? (x >> 15) * 255 : 255;
			unsigned want = a ? 0xff000000u : 0x70405060u;
			for (int i = 0; i < 3 && a; i++) {
				unsigned q;
				if (fmt == 444 || fmt == 4444) {
					q = (x >> (i * 4) & 15) * 17;
				} else if (fmt == 565 && i == 1) {
					q = x >> 5 & 63;
					q = (q << 2) | (q >> 4);
				} else {
					q = x >> (i * 5 + (fmt == 565 && i == 2)) & 31;
					q = (q << 3) | (q >> 2);
				}
				unsigned bg = 0x60 - 0x10 * i;
				want |= ((q * a + bg * (255 - a)) / 255) << (8 * i);
			}
			if ((uint32_t)dst != want)
				return 1;
		}
	}
	return 0;
}

static int check_lines(void) {
	const struct gfx_clip clip = {1, 2, 10, 9};
	for (int k = 0; k < 16; k++)
		for (int from = -2; from <= 12; from++)
			for (int to = -2; to <= 12; to++) {
				int32_t pixels[11 * 11] = {0};
				int fixed = (k & 8) ? 0 : 4;
				int vertical = k & 1;
				uint32_t color = (k & 2) ? 0xaa123456u : 0xff123456u;
				gfx_line(pixels, 11, &clip, vertical ? fixed : from, vertical ? from : fixed,
				        vertical ? fixed : to, vertical ? to : fixed, color, k & 4);
				for (int y = 0; y < 11; y++)
					for (int x = 0; x < 11; x++) {
						int i = vertical ? y : x;
						bool on = x >= 1 && x < 10 && y >= 2 && y < 9 && (vertical ? x : y) == fixed &&
						        i >= (from < to ? from : to) && i <= (from > to ? from : to) &&
						        (!(k & 4) || !((i - from) & 1));
						if ((uint32_t)pixels[y * 11 + x] != (on ? color : 0))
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

/* For each width, compare full rows, clipped rows and a backwards walk with
   the pixel-at-a-time result. Leave a guard row above and below the copy. */
static int check_rows(void) {
	int32_t src[24 * 3], dst[24 * 5], want[24 * 5];
	for (int mode = GFX_OPAQUE; mode <= GFX_MASKED; mode++) {
		for (int i = 0; i < 24 * 3; i++) {
			unsigned a = mode == GFX_BLEND && i % 3 == 0 ? 128 : i % 2 ? 255 : 0;
			src[i] = (int32_t)(a << 24 | (unsigned)i);
		}
		for (int n = 1; n <= 21; n++) {
			for (int pad = 0; pad <= 2; pad++) {
				int scan = n + pad, x = pad != 0;
				int dv = pad == 2 ? -n : n, sp = dv < 0 ? 2 * n : 0;
				memset(dst, 0x55, sizeof(dst));
				memcpy(want, dst, sizeof(dst));
				for (int r = 0; r < 3; r++)
					for (int c = 0; c < n; c++) {
						uint32_t p = (uint32_t)src[sp + r * dv + c];
						int i = (r + 1) * scan + x + c;
						if (mode == GFX_OPAQUE || (p >> 24) == 255)
							want[i] = (int32_t)(p | 0xff000000u);
						else if (p >> 24)
							want[i] = (int32_t)(0xff2a2a00u | ((p & 255) * 128 + 85 * 127) / 255);
					}
				gfx_blit(dst, scan, x, 1, x + n, 4, src, sp, 1, dv, mode);
				if (memcmp(dst, want, sizeof(dst)))
					return 1;
			}
		}
	}
	memset(dst, 0, sizeof(dst));
	dst[0] = -1;
	gfx_blit(dst, 16, 1, 0, 16, 1, dst, 0, 1, 16, GFX_MASKED);
	return dst[15] != -1;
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
	/* Contiguous pairs, an odd last pixel and unused transparent palette entries.
	 * At four bits the padding nibble must not contribute any alpha flags. */
	for (int depth = 4; depth <= 8; depth *= 2) {
		for (int last = 0; last <= 2; last++) {
			uint8_t raw[4] = {0, 2, 2, (uint8_t)last};
			if (depth == 4) {
				raw[1] = 0x22;
				raw[2] = (uint8_t)(last << 4);
			}
			int32_t pixels[4] = {0};
			size_t pos = 0;
			int flags = gfx_png_pass(raw, sizeof(raw), &pos, pixels, 3, 1, 3, 0, 0, 1, 1,
			        depth, 3, palette, 3, trns, 2, false, 0);
			uint32_t a = last < 2 ? trns[last] : 255;
			if (flags != (last == 2 ? 0 : last + 1) || pos != (depth == 4 ? 3u : 4u) ||
			    (uint32_t)pixels[0] != 0xff040506u || pixels[0] != pixels[1] || pixels[3] ||
			    (uint32_t)pixels[2] != (a << 24 | (uint32_t)palette[last]))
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

static int check_text(void) {
	/* Two glyphs at '?' and '@', including a negative left bearing. */
	const uint8_t table[] = {4, 3, 3, 255, 0, 0, 0, 0, 6, 5, 3, 1, 255, 0, 0, 3};
	const uint8_t pool[] = {0xe0, 0x40, 0x20, 0xf8, 0x88, 0x98};
	uint16_t text[39];
	const struct gfx_clip clip = {3, 1, 188, 7};
	for (int i = 0; i < 39; i++)
		text[i] = i % 3 == 0 ? '@' : i % 3 == 1 ? 0x401 : 0;
	for (int style = 0; style <= 3; style++) {
		int32_t got[192 * 8] = {0}, want[192 * 8] = {0};
		int x = -3;
		for (int i = 0; i < 39; i++) {
			bool at = text[i] == '@';
			gfx_glyph(want, 192, &clip, pool + (at ? 3 : 0), at ? 5 : 3, 3,
			        x + (at ? 1 : -1), at ? 3 : 2, style & 2, style & 1, 123);
			x += (at ? 6 : 4) + (style & 1);
		}
		int pen = gfx_text(got, 192, &clip, table, 2, pool, sizeof(pool), '?', text, 32,
		        -3, 5, style, 123);
		pen = gfx_text(got, 192, &clip, table, 2, pool, sizeof(pool), '?', text + 32, 7,
		        pen, 5, style, 123);
		int width = gfx_text(NULL, 0, NULL, table, 2, NULL, 0, '?', text, 39,
		        0, 0, style, 0);
		if (width != x + 3 || x != pen || memcmp(got, want, sizeof(got)))
			return 1;
	}
	return 0;
}

/* Visible cells of a scrolling map with an empty tile and animated indirection. */
static int check_tiles(void) {
	int32_t got[11 * 8], want[11 * 8], src[6 * 4];
	int32_t cells[] = {0, 1, 2, 0, -1, 0, 3, 4, 1, 3, 0, 0, -1, 2, 1, 0, 2, 1, 4, 3};
	int32_t tiles[] = {0, 4};
	struct gfx_clip clip = {1, 2, 10, 7};
	for (int mode = GFX_OPAQUE; mode <= GFX_MASKED; mode++) {
		for (int i = 0; i < 24; i++)
			src[i] = (int32_t)((i % 3 == 0 ? 0u : mode == GFX_BLEND ?
			        0x70000000u : 0xff000000u) | (unsigned)i * 0x10505);
		for (int ox = 0; ox < 3; ox++) {
			for (int oy = 0; oy < 2; oy++) {
				memset(got, 0x35, sizeof(got));
				memcpy(want, got, sizeof(got));
				for (int y = 0; y < 5; y++)
					for (int x = 0; x < 9; x++) {
						int u = ox + x, v = oy + y;
						int i = cells[1 + v / 2 * 5 + u / 3];
						if (i < 0)
							i = tiles[-i];
						if (i) {
							int sx = (i - 1) % 2 * 3 + u % 3;
							int sy = (i - 1) / 2 * 2 + v % 2;
							gfx_blit(want, 11, x + 1, y + 2, x + 2, y + 3,
							        src, sy * 6 + sx, 1, 6, mode);
						}
					}
				if (!gfx_tiles(got, 11, &clip, src, 24, 6, mode, 3, 2,
				            cells, 20, 5, 1, tiles, 2, ox, oy) ||
				        memcmp(got, want, sizeof(got)))
					return 1;
			}
		}
	}
	for (int i = 0; i < 3; i++) {
		cells[1] = i == 0 ? INT32_MIN : i == 1 ? 5 : -1;
		tiles[1] = -1;
		if (gfx_tiles(got, 11, &clip, src, 24, 6, 0, 3, 2, cells, 20, 5, 1, tiles, 2, 0, 0))
			return 1;
	}
	cells[1] = 1;
	return gfx_tiles(got, 11, &clip, src, 24, 6, 0, 3, 2, cells, 2, 5, 1, tiles, 2, 0, 0);
}

int main(void) {
	if (check_tiles()) {
		fprintf(stderr, "tile batch mismatch\n");
		return 1;
	}
	if (check_text()) {
		fprintf(stderr, "batched glyph mismatch\n");
		return 1;
	}
	if (check_indexed() || check_lines() || check_packed())
		return 1;
	if (check_mask()) {
		fprintf(stderr, "PNG mask mismatch\n");
		return 1;
	}
	int32_t pixels[] = {0x00123456, -1, 0x7f345678, -2, -3, -4};
	int32_t dot[6] = {0, 0x01000000, 0, 0, 0, 0};
	if (gfx_collide(pixels, 3, -3, 1, dot, 0, 1, 2, 2, 3) ||
	        !gfx_collide(pixels, 5, -3, -1, dot, 0, 1, 2, 2, 3))
		return 1;
	int32_t rotated[6], expected[] = {-2, 0x00123456, -3, -1, -4, 0x7f345678};
	if (!gfx_blit_inside(0, 0, 2, 3, 3, -3, 1, 6) ||
	        gfx_blit_inside(0, 0, 2, 3, 2, -3, 1, 6) ||
	        gfx_image_copy(rotated, 2, 3, pixels, 3, -3, 1) != 3 ||
	        memcmp(rotated, expected, sizeof(expected)) ||
	        gfx_image_copy(rotated, 2, 1, pixels, 0, 1, 3) != 1 ||
	        gfx_image_copy(rotated, 3, 1, pixels, 3, 1, 3) != 0) {
		fprintf(stderr, "raw ARGB copy mismatch\n");
		return 1;
	}
	if (check_fill()) {
		fprintf(stderr, "opaque fill mismatch\n");
		return 1;
	}
	if (check_rows()) {
		fprintf(stderr, "row blit mismatch\n");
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
