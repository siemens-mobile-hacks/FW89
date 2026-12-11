/* SPDX-License-Identifier: MIT */
#include "jpeg.h"

#include <stdlib.h>
#include <string.h>
#include "tjpgd.h"

#define POOL 8192 /* tjpgd's work area: its tables and one MCU */

struct src {
	const uint8_t *d;
	size_t len, pos;
	uint32_t *out;
	int w, h;
};

static size_t in(JDEC *jd, uint8_t *buf, size_t n) {
	struct src *s = jd->device;

	if (n > s->len - s->pos)
		n = s->len - s->pos;
	if (buf)
		memcpy(buf, s->d + s->pos, n);
	s->pos += n;
	return n;
}

static int out(JDEC *jd, void *bitmap, JRECT *r) {
	struct src *s = jd->device;
	const uint8_t *p = bitmap;

	for (int y = r->top; y <= r->bottom; y++)
		for (int x = r->left; x <= r->right; x++, p += 3)
			if (x < s->w && y < s->h)
				s->out[(size_t)y * (size_t)s->w + (size_t)x] =
				        0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
	return 1;
}

int java_jpeg_decode(const uint8_t *data, size_t len, uint32_t *pixels, int *w, int *h) {
	struct src s = {.d = data, .len = len, .out = pixels};
	JDEC jd;
	void *pool;
	int ret = -1;

	if (len < 4 || data[0] != 0xFF || data[1] != 0xD8)
		return -1;
	pool = malloc(POOL);
	if (!pool)
		return -1;
	if (jd_prepare(&jd, in, pool, POOL, &s) == JDR_OK && jd.width > 0 && jd.height > 0) {
		if (!pixels) {
			*w = jd.width;
			*h = jd.height;
			ret = 0;
		} else if (*w == jd.width && *h == jd.height) {
			s.w = *w;
			s.h = *h;
			ret = jd_decomp(&jd, out, 0) == JDR_OK ? 0 : -1;
		}
	}
	free(pool);
	return ret;
}
