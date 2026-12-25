/* SPDX-License-Identifier: MIT */
/*
 * GIF, FW89's own decoder (D76 amended 2026-12-11): memory follows the picture, never the file or
 * its frames. A still's rows go straight into the scaler (an interlaced one's frame is kept at a
 * byte a pixel first); an animation keeps one RGB565 canvas of the logical screen, and a frame
 * that "restores to previous" saves only its own rectangle. Frames reaching past the screen are
 * clipped. Disposal and background follow stb_image, which decoded GIFs before.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pic.h"

struct lzw {
	uint32_t codes[4096]; /* the code before it << 8 | its last index: one cache miss a step */
	uint8_t stack[4097];
	unsigned sp;
	int min, size, clear, next, old;
	uint8_t first;
	uint32_t bits;
	int nbits;
	unsigned block; /* data bytes left in the sub-block */
	bool end;       /* no more codes: the end code, the blocks' end or bad data */
	bool closed;    /* the blocks' terminator has been read */
};

struct frame {
	uint32_t x, y, w, h; /* as the file says; may reach past the screen */
	bool interlaced;
	int transparent; /* -1: none */
	unsigned dispose;
	uint32_t delay_ms;
	const uint8_t *pal;
};

struct gif {
	struct pic_src *src;
	struct pic_opts o;
	uint32_t w, h;
	struct pic_rect crop_at;
	const struct pic_rect *crop;
	uint8_t gpal[768], lpal[768];
	bool has_gpal;
	int bgindex;
	uint64_t first;   /* where the blocks after the header start */
	uint64_t data_at; /* the frame's LZW data: its code size byte */
	struct lzw l;
	uint8_t *row; /* a frame's row of indices */
	uint32_t row_cap;
	uint8_t *rgb;     /* the screen's width, RGB, or RGBA for a still */
	uint16_t *canvas; /* an animation's screen, RGB565; NULL for a still */
	uint16_t *saved;  /* the rectangle a "restore to previous" frame covered */
	size_t saved_cap;
	struct frame prev; /* the frame shown last: its rectangle and disposal */
	bool have_prev;
	uint32_t index;
	uint16_t clear565; /* transparent: the background the copy is shown over */
	size_t mem;        /* allocated, for mem_peak */
};

static inline uint16_t to565(const uint8_t *c) {
	return (uint16_t)((c[0] & 0xF8) << 8 | (c[1] & 0xFC) << 3 | c[2] >> 3);
}

/* --- LZW -------------------------------------------------------------------------------------- */

static int data_byte(struct gif *G) {
	struct lzw *L = &G->l;
	if (!L->block) {
		int n = psrc_byte(G->src);
		if (n <= 0) {
			L->closed = true;
			return -1;
		}
		L->block = (unsigned)n;
	}
	L->block--;
	return psrc_byte(G->src);
}

static bool lzw_start(struct gif *G) {
	struct lzw *L = &G->l;
	G->data_at = psrc_tell(G->src);
	int min = psrc_byte(G->src);
	L->sp = 0;
	L->bits = 0;
	L->nbits = 0;
	L->block = 0;
	L->end = L->closed = false;
	if (min < 1 || min > 8)
		return false;
	L->min = min;
	L->clear = 1 << min;
	L->size = min + 1;
	L->next = L->clear + 2;
	L->old = -1;
	for (int i = 0; i < L->clear; i++) {
		L->codes[i] = (uint32_t)i;
	}
	return true;
}

/* Up to n indices into out; fewer once the data ends. */
static uint32_t lzw_read(struct gif *G, uint8_t *out, uint32_t n) {
	struct lzw *L = &G->l;
	uint32_t k = 0;
	while (k < n) {
		if (L->sp) {
			out[k++] = L->stack[--L->sp];
			continue;
		}
		if (L->end)
			break;
		while (L->nbits < L->size) {
			int b = data_byte(G);
			if (b < 0) {
				L->end = true;
				return k;
			}
			L->bits |= (uint32_t)b << L->nbits;
			L->nbits += 8;
		}
		int c = (int)(L->bits & ((1u << L->size) - 1));
		L->bits >>= L->size;
		L->nbits -= L->size;
		if (c == L->clear) {
			L->size = L->min + 1;
			L->next = L->clear + 2;
			L->old = -1;
			continue;
		}
		if (c == L->clear + 1 || c > L->next || (L->old < 0 && c >= L->clear)) {
			L->end = true;
			break;
		}
		if (L->old < 0) {
			L->stack[L->sp++] = (uint8_t)c;
			L->first = (uint8_t)c;
			L->old = c;
			continue;
		}
		int cur = c;
		if (c == L->next) {
			L->stack[L->sp++] = L->first;
			cur = L->old;
		}
		while (cur >= L->clear) {
			uint32_t e = L->codes[cur];
			L->stack[L->sp++] = (uint8_t)e;
			cur = (int)(e >> 8);
		}
		L->stack[L->sp++] = (uint8_t)cur;
		L->first = (uint8_t)cur;
		if (L->next < 4096) {
			/* The data cache takes in lines on reads only. */
			if (!(L->next & 7))
				(void)*(volatile uint32_t *)&L->codes[L->next];
			L->codes[L->next] = (uint32_t)L->old << 8 | (uint8_t)cur;
			if (++L->next == 1 << L->size && L->size < 12)
				L->size++;
		}
		L->old = c;
	}
	return k;
}

/* Past the rest of the frame's data blocks. */
static bool lzw_finish(struct gif *G) {
	struct lzw *L = &G->l;
	if (L->closed)
		return true;
	if (!psrc_skip(G->src, L->block))
		return false;
	int n;
	while ((n = psrc_byte(G->src)) > 0)
		if (!psrc_skip(G->src, (uint64_t)n))
			return false;
	return n == 0;
}

/* --- Blocks ----------------------------------------------------------------------------------- */

static bool skip_blocks(struct pic_src *s) {
	int n;
	while ((n = psrc_byte(s)) > 0)
		if (!psrc_skip(s, (uint64_t)n))
			return false;
	return n == 0;
}

/* Reads up to the next frame's data: 1 with f filled in, 0 at the end (trailer, end of file or
   something that isn't a block). */
static int next_frame(struct gif *G, struct frame *f) {
	struct pic_src *s = G->src;
	memset(f, 0, sizeof(*f));
	f->transparent = -1;
	for (;;) {
		int c = psrc_byte(s);
		if (c == 0x21) {
			int label = psrc_byte(s);
			if (label == 0xF9) {
				int len = psrc_byte(s);
				uint8_t g[4];
				if (len < 0)
					return 0;
				if (len >= 4) {
					if (psrc_read(s, g, 4) != 4 || !psrc_skip(s, (uint64_t)len - 4))
						return 0;
					f->dispose = (g[0] >> 2) & 7;
					f->delay_ms = 10u * pic_le16(g + 1);
					f->transparent = g[0] & 1 ? g[3] : -1;
				} else if (!psrc_skip(s, (uint64_t)len)) {
					return 0;
				}
			}
			if (label < 0 || !skip_blocks(s))
				return 0;
		} else if (c == 0x2C) {
			uint8_t d[9];
			if (psrc_read(s, d, 9) != 9)
				return 0;
			f->x = pic_le16(d);
			f->y = pic_le16(d + 2);
			f->w = pic_le16(d + 4);
			f->h = pic_le16(d + 6);
			f->interlaced = d[8] & 0x40;
			if (d[8] & 0x80) {
				size_t n = 3u * (2u << (d[8] & 7));
				if (psrc_read(s, G->lpal, n) != n)
					return 0;
				memset(G->lpal + n, 0, sizeof(G->lpal) - n);
				f->pal = G->lpal;
			} else if (G->has_gpal) {
				f->pal = G->gpal;
			} else {
				return 0;
			}
			return lzw_start(G) ? 1 : 0;
		} else {
			return 0;
		}
	}
}

/* The source row of the frame's data row r. */
static uint32_t frame_row(const struct frame *f, uint32_t r) {
	if (!f->interlaced)
		return r;
	static const uint8_t start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
	for (unsigned p = 0; p < 4; p++) {
		uint32_t n = f->h > start[p] ? (f->h - start[p] + step[p] - 1) / step[p] : 0;
		if (r < n)
			return start[p] + r * step[p];
		r -= n;
	}
	return f->h;
}

/* The colour a disposed area or the first frame's uncovered screen gets. */
static void background(const struct gif *G, const struct frame *f, uint8_t rgb[3]) {
	if (G->bgindex >= 0 && f->transparent < 0) {
		memcpy(rgb, G->gpal + 3 * G->bgindex, 3);
	} else {
		rgb[0] = (uint8_t)(G->o.bg >> 16);
		rgb[1] = (uint8_t)(G->o.bg >> 8);
		rgb[2] = (uint8_t)G->o.bg;
	}
}

static bool row_for(struct gif *G, uint32_t w) {
	if (w <= G->row_cap)
		return true;
	uint8_t *m = realloc(G->row, w);
	if (!m)
		return false;
	G->mem += w - G->row_cap;
	G->row = m;
	G->row_cap = w;
	return true;
}

/* --- A still: rows straight into the scaler --------------------------------------------------- */

/* An interlaced still is held a band of rows at a time, a byte a pixel: one band up to 1 MP,
   the frame's data read again for each further band. */
#define BAND_BYTES (1024u * 1024u)

/* Frame rows [b0, b0 + n) of an interlaced frame into band. */
static void read_band(
        struct gif *G, const struct frame *f, uint8_t *band, uint32_t b0, uint32_t n) {
	if (b0 && (!psrc_seek(G->src, G->data_at) || !lzw_start(G)))
		return;
	memset(band, f->transparent >= 0 ? f->transparent : 0, (size_t)f->w * n);
	for (uint32_t r = 0; r < f->h; r++) {
		uint32_t y = frame_row(f, r);
		uint8_t *dst = y >= b0 && y - b0 < n ? band + (size_t)(y - b0) * f->w : G->row;
		if (lzw_read(G, dst, f->w) < f->w)
			break;
	}
}

static int still(struct gif *G, struct pic *p, const struct frame *f) {
	struct pic_sink k;
	uint8_t bg[4] = {0, 0, 0, 255};
	uint8_t *band = NULL;
	uint32_t *line = (uint32_t *)(void *)G->rgb, pal[256], bgw;
	uint32_t fw = f->w, fh = f->h, rows = 0, b0 = 0;
	int ret = psink_init(&k, G->w, G->h, G->crop, p->w, p->h, G->o.bg, p->px);
	if (ret)
		return ret;
	background(G, f, bg);
	memcpy(&bgw, bg, 4);
	for (unsigned i = 0; i < 256; i++) {
		uint8_t c[4] = {f->pal[3 * i], f->pal[3 * i + 1], f->pal[3 * i + 2], 255};
		memcpy(&pal[i], c, 4);
	}
	if (f->transparent >= 0)
		pal[f->transparent] = bgw;
	G->src->want_ahead = true;
	if (f->interlaced && fw && fh) {
		rows = BAND_BYTES / fw;
		rows = rows < 8 ? 8 : rows > fh ? fh : rows;
		if (!pic_room((uint64_t)fw * rows) || !(band = malloc((size_t)fw * rows))) {
			psink_free(&k);
			return -ENOMEM;
		}
		G->mem += (size_t)fw * rows;
		read_band(G, f, band, 0, rows);
	}
	for (uint32_t y = 0; y < G->h; y++) {
		uint32_t x = 0;
		if (y >= f->y && y - f->y < fh) {
			uint32_t fy = y - f->y, got = fw;
			const uint8_t *in = G->row;
			if (band) {
				if (fy >= b0 + rows) {
					b0 += rows;
					read_band(G, f, band, b0, rows < fh - b0 ? rows : fh - b0);
				}
				in = band + (size_t)(fy - b0) * fw;
			} else {
				got = lzw_read(G, G->row, fw);
			}
			for (; x < f->x && x < G->w; x++)
				line[x] = bgw;
			for (uint32_t i = 0; i < got && x < G->w; i++, x++)
				line[x] = pal[in[i]];
		}
		for (; x < G->w; x++)
			line[x] = bgw;
		psink_row(&k, G->rgb, 4);
		if (!(y & 15) && !psrc_progress(G->src, (unsigned)((uint64_t)y * 1000 / G->h))) {
			ret = -ECANCELED;
			break;
		}
	}
	psink_free(&k);
	free(band);
	return ret;
}

/* --- An animation: the canvas ----------------------------------------------------------------- */

static void fill_rect(struct gif *G, const struct frame *f, uint16_t c) {
	for (uint32_t y = f->y; y < G->h && y - f->y < f->h; y++)
		for (uint32_t x = f->x; x < G->w && x - f->x < f->w; x++)
			G->canvas[(size_t)y * G->w + x] = c;
}

/* The rectangle's part on the screen, to or from saved. */
static void copy_rect(struct gif *G, const struct frame *f, bool save) {
	size_t i = 0;
	for (uint32_t y = f->y; y < G->h && y - f->y < f->h; y++)
		for (uint32_t x = f->x; x < G->w && x - f->x < f->w; x++, i++) {
			uint16_t *c = &G->canvas[(size_t)y * G->w + x];
			if (save)
				G->saved[i] = *c;
			else
				*c = G->saved[i];
		}
}

static bool save_rect(struct gif *G, const struct frame *f) {
	size_t n = (size_t)(f->x < G->w ? (f->w < G->w - f->x ? f->w : G->w - f->x) : 0) *
	           (f->y < G->h ? (f->h < G->h - f->y ? f->h : G->h - f->y) : 0);
	if (n > G->saved_cap) {
		uint16_t *m = realloc(G->saved, n * 2);
		if (!m)
			return false;
		G->mem += (n - G->saved_cap) * 2;
		G->saved = m;
		G->saved_cap = n;
	}
	copy_rect(G, f, true);
	return true;
}

static int animate(struct gif *G, struct pic *p, struct frame *f) {
	uint8_t bg[3];
	if (!G->have_prev) {
		background(G, f, bg);
		uint16_t c = G->bgindex >= 0 && f->transparent < 0 ? to565(bg) : G->clear565;
		for (size_t i = 0; i < (size_t)G->w * G->h; i++)
			G->canvas[i] = c;
	} else if (G->prev.dispose == 2) {
		background(G, &G->prev, bg);
		fill_rect(
		        G, &G->prev, G->bgindex >= 0 && G->prev.transparent < 0 ? to565(bg) : G->clear565);
	} else if (G->prev.dispose == 3 && G->saved) {
		copy_rect(G, &G->prev, false);
	}
	bool saved = f->dispose == 3 && save_rect(G, f);
	if (f->dispose == 3 && !saved)
		f->dispose = 2; /* nothing to go back to: the background, as stb_image does */
	for (uint32_t r = 0; r < f->h; r++) {
		uint32_t y = f->y + frame_row(f, r), got = lzw_read(G, G->row, f->w);
		for (uint32_t x = 0; x < got && y < G->h && f->x + x < G->w; x++)
			if (G->row[x] != f->transparent)
				G->canvas[(size_t)y * G->w + f->x + x] = to565(f->pal + 3 * G->row[x]);
		if (got < f->w)
			break;
	}
	G->prev = *f;
	G->have_prev = true;
	struct pic_sink k;
	int ret = psink_init(&k, G->w, G->h, G->crop, p->w, p->h, G->o.bg, p->px);
	for (uint32_t y = 0; ret == 0 && y < G->h; y++) {
		const uint16_t *c = G->canvas + (size_t)y * G->w;
		uint8_t *o = G->rgb;
		for (uint32_t x = 0; x < G->w; x++, o += 3) {
			o[0] = (uint8_t)(c[x] >> 8 & 0xF8);
			o[0] |= o[0] >> 5;
			o[1] = (uint8_t)(c[x] >> 3 & 0xFC);
			o[1] |= o[1] >> 6;
			o[2] = (uint8_t)(c[x] << 3);
			o[2] |= o[2] >> 5;
		}
		psink_row(&k, G->rgb, 3);
	}
	psink_free(&k);
	return ret;
}

/* --- The calls -------------------------------------------------------------------------------- */

static void restart(struct gif *G) {
	psrc_seek(G->src, G->first);
	G->have_prev = false;
	G->index = 0;
}

/* The next frame into p->px; after the last one (or a damaged one after good ones), the first. */
static int gif_frame(struct gif *G, struct pic *p) {
	for (int tries = 0; tries < 2; tries++) {
		struct frame f;
		if (next_frame(G, &f) != 1) {
			if (G->src->cancelled)
				return -ECANCELED;
			if (!G->index || G->src->failed)
				return psrc_error(G->src, -EBADMSG);
			restart(G);
			continue;
		}
		if (!row_for(G, f.w))
			return -ENOMEM;
		int ret = G->canvas ? animate(G, p, &f) : still(G, p, &f);
		if (ret)
			return ret;
		if (G->src->cancelled)
			return -ECANCELED;
		if (!lzw_finish(G) && !G->canvas && G->src->failed)
			return -EIO;
		p->frame = G->index++;
		p->delay_ms = f.delay_ms >= 20 ? f.delay_ms : 100;
		return 0;
	}
	return -EBADMSG;
}

static void gif_free(struct gif *G) {
	free(G->row);
	free(G->rgb);
	free(G->canvas);
	free(G->saved);
	free(G);
}

int pic_gif_open(struct pic_job *j) {
	uint64_t px = (uint64_t)j->info.w * j->info.h;
	bool animated = j->info.flags & PIC_F_ANIMATED;
	if (animated && px > PIC_WHOLE_MAX_PIXELS)
		return -EFBIG;
	size_t fixed = sizeof(struct gif) + (size_t)j->info.w * 4;
	if (!pic_room(fixed + (animated ? px * 2 : 0)))
		return -ENOMEM;
	struct gif *G = calloc(1, sizeof(*G));
	if (!G)
		return -ENOMEM;
	G->src = j->src;
	G->o = *j->o;
	G->w = j->info.w;
	G->h = j->info.h;
	if (j->crop) {
		G->crop_at = *j->crop;
		G->crop = &G->crop_at;
	}
	G->mem = fixed;
	G->rgb = malloc((size_t)G->w * 4);
	if (animated) {
		G->canvas = malloc((size_t)px * 2);
		G->mem += (size_t)px * 2;
	}
	if (!row_for(G, G->w) || !G->rgb || (animated && !G->canvas)) {
		gif_free(G);
		return -ENOMEM;
	}
	G->clear565 =
	        to565((uint8_t[]){(uint8_t)(G->o.bg >> 16), (uint8_t)(G->o.bg >> 8), (uint8_t)G->o.bg});
	j->src->o = &G->o;
	uint8_t h[13];
	psrc_seek(j->src, 0);
	int ret = 0;
	if (psrc_read(j->src, h, 13) != 13) {
		ret = psrc_error(j->src, -EBADMSG);
	} else {
		G->bgindex = -1;
		if (h[10] & 0x80) {
			size_t n = 3u * (2u << (h[10] & 7));
			G->has_gpal = psrc_read(j->src, G->gpal, n) == n;
			if (G->has_gpal && h[11] < n / 3)
				G->bgindex = h[11];
		}
		G->first = psrc_tell(j->src);
		j->src->by_bytes = G->canvas != NULL;
		ret = gif_frame(G, j->p);
		j->src->by_bytes = false;
	}
	G->o.progress = NULL;
	j->p->mem_peak = (uint32_t)(G->mem + (size_t)j->p->w * j->p->h * 2 + (size_t)j->p->w * 16 +
	                            (size_t)G->w * 2);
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
	psrc_free(G->src);
	if (G->src->fd >= 0)
		close(G->src->fd);
	free(G->src);
	gif_free(G);
	p->priv = NULL;
}
