/* SPDX-License-Identifier: MIT */
/*
 * Uncompressed BMP (8 and 24 bits), TGA (24 and 32 bits) and binary PPM (8 bits a sample): rows
 * straight from the file into the scaler, the bottom one first where the file has it so. The other
 * kinds are stb.c's.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "pic.h"

struct raw {
	uint64_t at;     /* the first row in the file */
	uint32_t stride; /* bytes from a row to the next */
	uint8_t bytes;   /* of a pixel */
	bool bgr, up;    /* up: the bottom row is first */
	uint32_t pal[256];
};

static bool bmp(struct pic_src *s, const struct pic_info *info, struct raw *r) {
	uint8_t h[54];
	if (psrc_read(s, h, sizeof(h)) != sizeof(h))
		return false;
	uint32_t hs = pic_le32(h + 14), bpp = pic_le16(h + 28), used = pic_le32(h + 46);
	int32_t height = (int32_t)pic_le32(h + 22);
	r->at = pic_le32(h + 10);
	if (hs < 40 || hs > 124 || pic_le32(h + 30) || (bpp != 24 && bpp != 8) || r->at < 14 + hs)
		return false;
	r->bytes = (uint8_t)(bpp / 8);
	r->bgr = true;
	r->up = height > 0;
	r->stride = (info->w * r->bytes + 3) & ~3u;
	if (bpp == 8) {
		uint8_t c[4];
		used = used && used < 256 ? used : 256;
		if (!psrc_seek(s, 14 + hs))
			return false;
		for (unsigned i = 0; i < 256; i++) {
			uint8_t rgba[4] = {0, 0, 0, 255};
			if (i < used && 14 + hs + (i + 1) * 4 <= r->at) {
				if (psrc_read(s, c, 4) != 4)
					return false;
				rgba[0] = c[2], rgba[1] = c[1], rgba[2] = c[0];
			}
			memcpy(&r->pal[i], rgba, 4);
		}
	}
	return true;
}

static bool tga(struct pic_src *s, const struct pic_info *info, struct raw *r) {
	uint8_t h[18];
	if (psrc_read(s, h, sizeof(h)) != sizeof(h) || h[1] || h[2] != 2 ||
	        (h[16] != 24 && h[16] != 32) || (h[17] & 0x10))
		return false;
	r->at = 18u + h[0];
	r->bytes = h[16] / 8;
	r->bgr = true;
	r->up = !(h[17] & 0x20);
	r->stride = info->w * r->bytes;
	return true;
}

static bool ppm(struct pic_src *s, const struct pic_info *info, struct raw *r) {
	uint32_t v[3];
	if (psrc_byte(s) != 'P' || psrc_byte(s) != '6')
		return false;
	int c = psrc_byte(s);
	for (int i = 0; i < 3; i++) {
		while (c == ' ' || (c >= '\t' && c <= '\r') || c == '#') {
			if (c == '#')
				while (c >= 0 && c != '\n' && c != '\r')
					c = psrc_byte(s);
			c = psrc_byte(s);
		}
		if (c < '0' || c > '9')
			return false;
		for (v[i] = 0; c >= '0' && c <= '9' && v[i] < 100000; c = psrc_byte(s))
			v[i] = v[i] * 10 + (uint32_t)(c - '0');
	}
	if (v[0] != info->w || v[1] != info->h || v[2] != 255)
		return false;
	r->at = psrc_tell(s); /* one white space byte, read above */
	r->bytes = 3;
	r->stride = info->w * 3;
	return true;
}

int pic_raw(struct pic_job *j) {
	struct pic_src *s = j->src;
	uint32_t w = j->info.w, h = j->info.h;
	struct raw *r = calloc(1, sizeof(*r));
	if (!r)
		return -ENOMEM;
	psrc_seek(s, 0);
	bool ok = j->info.format == PIC_BMP   ? bmp(s, &j->info, r)
	          : j->info.format == PIC_TGA ? tga(s, &j->info, r)
	          : j->info.format == PIC_PNM ? ppm(s, &j->info, r)
	                                      : false;
	if (!ok || (uint64_t)w * h > PIC_WHOLE_MAX_PIXELS || !psrc_seek(s, r->at)) {
		free(r);
		return -ENOTSUP;
	}
	struct pic_sink k;
	int ret = psink_init(&k, w, h, j->crop, j->tw, j->th, j->o->bg, j->p->px);
	if (ret) {
		free(r);
		return ret;
	}
	if (r->up)
		psink_flip(&k, h);
	uint8_t *row = malloc(r->stride);
	uint32_t *rgba = r->bytes == 1 ? malloc((size_t)w * 4) : NULL;
	if (!row || (r->bytes == 1 && !rgba))
		ret = -ENOMEM;
	s->want_ahead = true;
	for (uint32_t y = 0; !ret && !psink_done(&k) && y < h; y++) {
		/* The last row's padding may be missing. */
		size_t n = psrc_read(s, row, r->stride);
		if (n < (size_t)w * r->bytes) {
			ret = psrc_error(s, -EBADMSG);
			break;
		}
		if (r->bytes == 1) {
			for (uint32_t x = 0; x < w; x++)
				rgba[x] = r->pal[row[x]];
			psink_row(&k, (const uint8_t *)rgba, 4);
		} else {
			if (r->bgr)
				for (uint8_t *p = row, *end = row + (size_t)w * r->bytes; p < end; p += r->bytes) {
					uint8_t b = p[0];
					p[0] = p[2];
					p[2] = b;
				}
			psink_row(&k, row, r->bytes);
		}
		if (!psrc_progress(s, (unsigned)((uint64_t)y * 1000 / h)))
			ret = -ECANCELED;
	}
	free(rgba);
	free(row);
	psink_free(&k);
	free(r);
	return ret;
}
