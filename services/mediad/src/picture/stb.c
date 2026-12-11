/* SPDX-License-Identifier: MIT */
/*
 * stb_image's decoders: progressive JPEG (and the baseline kinds TJpgDec refuses), BMP, TGA, PNM
 * and the BMP entries of ICO files, each decoded whole and then scaled; GIF a frame at a time,
 * through stb_image's own frame decoder (stbi__gif_load_next, reachable because the
 * implementation is compiled here), so that an animation needs only its canvas and the frame it
 * restores to.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pic.h"

#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_PNM
#define STBI_MAX_DIMENSIONS ((int)PIC_MAX_SIDE)
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wunused-value"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* The reader stb_image gets: the source, after a made-up file header for an ICO's DIB. */
struct sctx {
	struct pic_src *src;
	uint8_t head[14 + 124];
	uint32_t head_len, head_at;
};

static int cb_read(void *user, char *data, int size) {
	struct sctx *c = user;
	int done = 0;
	while (size > 0 && c->head_at < c->head_len) {
		*data++ = (char)c->head[c->head_at++];
		size--;
		done++;
	}
	return done + (int)psrc_read(c->src, data, (size_t)size);
}

static void cb_skip(void *user, int n) {
	struct sctx *c = user;
	if (n < 0)
		psrc_seek(c->src, psrc_tell(c->src) >= (uint64_t)-(int64_t)n ? psrc_tell(c->src) + n : 0);
	else
		psrc_skip(c->src, (uint64_t)n);
}

static int cb_eof(void *user) {
	struct sctx *c = user;
	return c->head_at >= c->head_len &&
	       (psrc_tell(c->src) >= c->src->size || c->src->failed || c->src->cancelled);
}

static const stbi_io_callbacks cbs = {cb_read, cb_skip, cb_eof};

/* An ICO's DIB as a BMP file: the file header in front, the height halved (the DIB holds the
   AND mask's rows too). */
static int dib_head(struct sctx *c, uint16_t bpp) {
	uint8_t *h = c->head + 14;
	psrc_seek(c->src, 0);
	if (psrc_read(c->src, h, 4) != 4)
		return -EBADMSG;
	uint32_t hs = pic_le32(h);
	if (hs < 40 || hs > 124 || psrc_read(c->src, h + 4, hs - 4) != hs - 4)
		return -EBADMSG;
	uint32_t ht = pic_le32(h + 8) / 2, comp = pic_le32(h + 16), used = pic_le32(h + 32);
	h[8] = (uint8_t)ht;
	h[9] = (uint8_t)(ht >> 8);
	h[10] = (uint8_t)(ht >> 16);
	h[11] = (uint8_t)(ht >> 24);
	uint32_t colours = bpp <= 8 ? (used && used <= 256u ? used : 1u << bpp) : 0;
	uint32_t off = 14 + hs + (comp == 3 && hs == 40 ? 12 : 0) + colours * 4;
	uint32_t size = 14 + c->src->size;
	memcpy(c->head, "BM", 2);
	memcpy(c->head + 2,
	        (uint8_t[]){(uint8_t)size, (uint8_t)(size >> 8), (uint8_t)(size >> 16),
	                (uint8_t)(size >> 24)},
	        4);
	memset(c->head + 6, 0, 4);
	memcpy(c->head + 10, (uint8_t[]){(uint8_t)off, (uint8_t)(off >> 8), 0, 0}, 4);
	c->head_len = 14 + hs;
	c->head_at = 0;
	return 0;
}

static int rewind_ctx(struct sctx *c, const struct pic_job *j) {
	memset(c, 0, sizeof(*c));
	c->src = j->src;
	if (j->info.format == PIC_ICO)
		return dib_head(c, j->ex.ico_bpp);
	psrc_seek(c->src, 0);
	return 0;
}

/* The heap a whole decoding takes at its peak, roughly. */
static uint64_t need(const struct pic_job *j, int comp) {
	uint64_t px = (uint64_t)j->info.w * j->info.h;
	if (j->info.format == PIC_JPEG) {
		uint64_t samples = px * (j->ex.spp4 ? j->ex.spp4 : 12) / 4;
		/* Progressive: every coefficient (2 bytes a sample) and the planes; then RGB. */
		return (j->info.flags & PIC_F_PROGRESSIVE ? samples * 3 : samples) + px * 3 + 65536;
	}
	return px * (uint64_t)(comp == 2 || comp == 4 ? 4 : 3) * 2 + 65536;
}

int pic_stb(struct pic_job *j) {
	struct sctx c;
	int w, h, comp, ret;
	if ((ret = rewind_ctx(&c, j)) != 0)
		return ret;
	if (!stbi_info_from_callbacks(&cbs, &c, &w, &h, &comp))
		return psrc_error(j->src, -EBADMSG);
	if ((uint32_t)w != j->info.w || (uint32_t)h != j->info.h)
		return -EBADMSG;
	if ((uint64_t)w * h > PIC_WHOLE_MAX_PIXELS)
		return -EFBIG;
	if (!pic_room(need(j, comp)))
		return -ENOMEM;
	if ((ret = rewind_ctx(&c, j)) != 0)
		return ret;
	int bpp = comp == 2 || comp == 4 ? 4 : 3;
	j->src->by_bytes = true;
	stbi_uc *px = stbi_load_from_callbacks(&cbs, &c, &w, &h, &comp, bpp);
	j->src->by_bytes = false;
	if (!px)
		return psrc_error(j->src, -EBADMSG);
	struct pic_sink k;
	ret = psink_init(&k, (uint32_t)w, (uint32_t)h, j->tw, j->th, j->o->bg, j->p->px);
	for (int y = 0; ret == 0 && y < h; y++)
		psink_row(&k, px + (size_t)y * w * bpp, (unsigned)bpp);
	psink_free(&k);
	stbi_image_free(px);
	return ret;
}

/* --- GIF ------------------------------------------------------------------------------------ */

struct gif {
	struct pic_src *src;
	struct pic_opts o;
	struct sctx c;
	stbi__context ctx;
	stbi__gif g;
	uint8_t *saved; /* the frame a "restore to previous" frame goes back to; NULL for a still */
	bool have_saved;
	uint32_t index; /* of the next frame */
};

static void gif_start(struct gif *G) {
	free(G->g.out);
	memset(&G->g, 0, sizeof(G->g));
	memset(&G->c, 0, sizeof(G->c));
	G->c.src = G->src;
	G->have_saved = false;
	G->index = 0;
	psrc_seek(G->src, 0);
	stbi__start_callbacks(&G->ctx, (stbi_io_callbacks *)&cbs, &G->c);
}

static void gif_free(struct gif *G) {
	free(G->g.out);
	free(G->saved);
	free(G);
}

/* The next frame into p->px; after the last one (or a damaged one after good ones), the first. */
static int gif_frame(struct gif *G, struct pic *p) {
	for (int tries = 0; tries < 2; tries++) {
		int comp;
		stbi_uc *u = stbi__gif_load_next(&G->ctx, &G->g, &comp, 4, G->have_saved ? G->saved : NULL);
		if (G->src->cancelled)
			return -ECANCELED;
		if (!u || u == (stbi_uc *)&G->ctx) {
			if (!G->index || G->src->failed)
				return psrc_error(G->src, -EBADMSG);
			gif_start(G);
			continue;
		}
		if ((uint32_t)G->g.w != p->info.w || (uint32_t)G->g.h != p->info.h)
			return -EBADMSG;
		struct pic_sink k;
		int ret = psink_init(&k, p->info.w, p->info.h, p->w, p->h, G->o.bg, p->px);
		for (uint32_t y = 0; ret == 0 && y < p->info.h; y++)
			psink_row(&k, u + (size_t)y * p->info.w * 4, 4);
		psink_free(&k);
		if (ret)
			return ret;
		p->frame = G->index++;
		p->delay_ms = G->g.delay >= 20 ? (uint32_t)G->g.delay : 100;
		if (G->saved && (G->g.eflags & 0x1C) != 0x0C) {
			memcpy(G->saved, G->g.out, (size_t)p->info.w * p->info.h * 4);
			G->have_saved = true;
		}
		return 0;
	}
	return -EBADMSG;
}

int pic_gif_open(struct pic_job *j) {
	uint64_t px = (uint64_t)j->info.w * j->info.h;
	bool animated = j->info.flags & PIC_F_ANIMATED;
	if (px > PIC_WHOLE_MAX_PIXELS)
		return -EFBIG;
	if (!pic_room(px * 4 * (animated ? 2 : 1) + sizeof(struct gif) + 65536))
		return -ENOMEM;
	struct gif *G = calloc(1, sizeof(*G));
	if (!G || (animated && !(G->saved = malloc(px * 4)))) {
		free(G);
		return -ENOMEM;
	}
	G->src = j->src;
	G->o = *j->o;
	j->src->o = &G->o;
	gif_start(G);
	j->src->by_bytes = true;
	int ret = gif_frame(G, j->p);
	j->src->by_bytes = false;
	G->o.progress = NULL;
	if (ret || !animated) {
		j->src->o = j->o;
		gif_free(G);
		return ret;
	}
	j->p->priv = G;
	return 0;
}

int pic_gif_next(struct pic *p) {
	return gif_frame(p->priv, p);
}

void pic_gif_close(struct pic *p) {
	struct gif *G = p->priv;
	if (G->src->fd >= 0)
		close(G->src->fd);
	free(G->src);
	gif_free(G);
	p->priv = NULL;
}
