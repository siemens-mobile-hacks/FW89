/* SPDX-License-Identifier: MIT */
/* Baseline JPEG through TJpgDec, scaled 1/2..1/8 while decoding and streamed a row of MCUs at a
   time; progressive JPEG and the kinds TJpgDec refuses go to stb_image (stb.c). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "pic.h"
#include "tjpgd.h"

#define POOL 8192 /* TJpgDec's work area: tables and one MCU */

struct jctx {
	struct pic_job *j;
	struct pic_sink k;
	uint8_t *strip; /* one row of MCUs, sw x strip_h RGB */
	uint32_t sw, sh, strip_h, top;
};

static size_t in(JDEC *jd, uint8_t *buf, size_t n) {
	struct jctx *c = jd->device;
	if (buf)
		return psrc_read(c->j->src, buf, n);
	return psrc_skip(c->j->src, n) ? n : 0;
}

static int out(JDEC *jd, void *bitmap, JRECT *r) {
	struct jctx *c = jd->device;
	const uint8_t *px = bitmap;
	uint32_t w = (uint32_t)(r->right - r->left + 1);
	if (r->left == 0)
		c->top = r->top;
	if (r->top < c->sh && r->left < c->sw) {
		uint32_t cw = r->left + w > c->sw ? c->sw - r->left : w;
		for (uint32_t y = r->top; y <= r->bottom && y - c->top < c->strip_h; y++)
			memcpy(c->strip + ((size_t)(y - c->top) * c->sw + r->left) * 3,
			        px + (size_t)(y - r->top) * w * 3, (size_t)cw * 3);
	}
	if (r->right + 1u >= c->sw) {
		uint32_t last = r->bottom < c->sh - 1 ? r->bottom : c->sh - 1;
		for (uint32_t y = c->top; y <= last && y - c->top < c->strip_h; y++)
			psink_row(&c->k, c->strip + (size_t)(y - c->top) * c->sw * 3, 3);
		if (!psrc_progress(c->j->src, (unsigned)((uint64_t)c->k.y * 1000 / c->sh)))
			return 0;
	}
	return 1;
}

int pic_jpeg(struct pic_job *j) {
	if (j->info.flags & PIC_F_PROGRESSIVE)
		return pic_stb(j);
	struct jctx c;
	JDEC jd;
	void *pool = malloc(POOL);
	if (!pool)
		return -ENOMEM;
	memset(&c, 0, sizeof(c));
	c.j = j;
	JRESULT r = jd_prepare(&jd, in, pool, POOL, &c);
	if (r == JDR_FMT3) {
		free(pool);
		psrc_seek(j->src, 0);
		return pic_stb(j);
	}
	if (r != JDR_OK) {
		free(pool);
		return psrc_error(j->src, r == JDR_MEM1 || r == JDR_MEM2 ? -ENOMEM : -EBADMSG);
	}
	uint8_t scale = 0;
	while (scale < 3 && (uint32_t)(jd.width >> (scale + 1)) >= j->tw &&
	        (uint32_t)(jd.height >> (scale + 1)) >= j->th)
		scale++;
	c.sw = jd.width >> scale;
	c.sh = jd.height >> scale;
	c.strip_h = ((uint32_t)jd.msy * 8) >> scale;
	if (!c.strip_h)
		c.strip_h = 1;
	int ret = psink_init(&c.k, c.sw, c.sh, j->tw, j->th, j->o->bg, j->p->px);
	if (ret == 0 && !(c.strip = malloc((size_t)c.sw * c.strip_h * 3)))
		ret = -ENOMEM;
	if (ret == 0) {
		r = jd_decomp(&jd, out, scale);
		if (r != JDR_OK || !psink_done(&c.k))
			ret = psrc_error(j->src, r == JDR_INTR && j->src->cancelled ? -ECANCELED : -EBADMSG);
	}
	free(c.strip);
	psink_free(&c.k);
	free(pool);
	return ret;
}
