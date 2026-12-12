/* SPDX-License-Identifier: MIT */
/* WBMP (type 0, one bit a pixel, row by row) and ICO/CUR (the largest entry: a PNG, or a DIB
   through stb_image's BMP decoder). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "pic.h"

int pic_wbmp(struct pic_job *j) {
	struct pic_src *s = j->src;
	uint32_t w = j->info.w, h = j->info.h, n = (w + 7) / 8;
	/* The header: two zero bytes and two numbers of up to four bytes each. */
	psrc_seek(s, 2);
	for (int i = 0; i < 2; i++) {
		int c;
		do
			c = psrc_byte(s);
		while (c >= 0 && (c & 0x80));
		if (c < 0)
			return psrc_error(s, -EBADMSG);
	}
	uint8_t *bits = malloc(n), *rgb = malloc((size_t)w * 3);
	struct pic_sink k;
	int ret = !bits || !rgb ? -ENOMEM
	                        : psink_init(&k, w, h, j->crop, j->tw, j->th, j->o->bg, j->p->px);
	for (uint32_t y = 0; !ret && y < h; y++) {
		if (psrc_read(s, bits, n) != n) {
			ret = psrc_error(s, -EBADMSG);
			break;
		}
		for (uint32_t x = 0; x < w; x++)
			memset(rgb + x * 3, bits[x / 8] >> (7 - x % 8) & 1 ? 255 : 0, 3);
		psink_row(&k, rgb, 3);
		if (!psrc_progress(s, (unsigned)((uint64_t)y * 1000 / h)))
			ret = -ECANCELED;
	}
	if (bits && rgb)
		psink_free(&k);
	free(bits);
	free(rgb);
	return ret;
}

int pic_ico(struct pic_job *j) {
	struct pic_src *s = j->src;
	/* From here on the source is the entry alone. */
	s->base = j->ex.ico_off;
	s->size = j->ex.ico_size;
	s->pos = s->len = s->at = 0;
	return j->ex.ico_png ? pic_png(j) : pic_stb(j);
}
