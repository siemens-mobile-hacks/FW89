/* SPDX-License-Identifier: MIT */
#include "gfx.h"
#include <stdio.h>

int main(void) {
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
