/* SPDX-License-Identifier: MIT */
/*
 * PNG, read a chunk at a time and inflated through miniz's tinfl into a 32 KiB window, so that a
 * picture that isn't interlaced needs two rows and the scaler beside the window. An interlaced
 * (Adam7) picture is put together in an RGB copy of its full size first. Every colour type and
 * bit depth; tRNS; no gamma or colour profiles. CRCs are not checked.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "miniz.h"
#include "pic.h"

/* Inflated and used up a piece at a time, so that the piece stays in the data cache. */
#define PIECE      4096u
#define CACHE_LINE 32u

static const uint8_t adam_sx[7] = {0, 4, 0, 2, 0, 1, 0}, adam_sy[7] = {0, 0, 4, 0, 2, 0, 1},
                     adam_dx[7] = {8, 8, 4, 4, 2, 2, 1}, adam_dy[7] = {8, 8, 8, 4, 4, 2, 2};

struct png {
	struct pic_job *j;
	struct pic_src *s;
	uint32_t w, h;
	uint8_t depth, ctype, interlace, channels;
	uint32_t pal[256]; /* R, G, B, A bytes */
	unsigned npal;
	bool has_key;
	uint16_t key[3];
	unsigned pixel_bytes; /* for the filters: at least 1 */
	/* The pass and row being read: pass 0 only, unless interlaced. */
	unsigned pass;
	uint32_t pw, ph, row;
	size_t row_bytes, fill; /* of cur, the filter byte included */
	uint8_t *cur, *prev;    /* in rows, their pixels on a word */
	uint8_t *rows;
	uint32_t *rgba;
	uint8_t *full; /* interlaced: w x h RGB */
	uint64_t rows_done, rows_total;
	bool complete;
	struct pic_sink k;
	/* The image data, across IDAT chunks. */
	uint32_t idat_left;
	bool idat_end;
	const uint8_t *in;
	size_t in_len, in_at;
};

static uint32_t pass_size(uint32_t n, uint8_t start, uint8_t step) {
	return n > start ? (n - start + step - 1) / step : 0;
}

/* Sets up the next pass that has pixels; false when there is none left. */
static bool next_pass(struct png *g) {
	while (g->pass < (g->interlace ? 7u : 1u)) {
		g->pw = g->interlace ? pass_size(g->w, adam_sx[g->pass], adam_dx[g->pass]) : g->w;
		g->ph = g->interlace ? pass_size(g->h, adam_sy[g->pass], adam_dy[g->pass]) : g->h;
		if (g->pw && g->ph) {
			g->row = 0;
			g->fill = 0;
			g->row_bytes = ((size_t)g->pw * g->channels * g->depth + 7) / 8 + 1;
			memset(g->prev, 0, g->row_bytes);
			return true;
		}
		g->pass++;
	}
	return false;
}

static inline unsigned paeth(int a, int b, int c) {
	int pa = b - c, pb = a - c, pc = pa + pb;
	pa = pa < 0 ? -pa : pa;
	pb = pb < 0 ? -pb : pb;
	pc = pc < 0 ? -pc : pc;
	return (unsigned)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

/* A channel at a time, so that the pixel on the left stays in a register. */
static bool unfilter(struct png *g) {
	uint8_t *x = g->cur + 1;
	const uint8_t *u = g->prev + 1;
	size_t n = g->row_bytes - 1, bpp = g->pixel_bytes;
	switch (g->cur[0]) {
		case 0:
			break;
		case 1:
			for (size_t ch = 0; ch < bpp; ch++) {
				unsigned a = 0;
				for (size_t i = ch; i < n; i += bpp)
					x[i] = (uint8_t)(a = (a + x[i]) & 0xFF);
			}
			break;
		case 2: {
			uint32_t *xw = (uint32_t *)(void *)x;
			const uint32_t *uw = (const uint32_t *)(const void *)u;
			/* The bytes past the row's end are the buffer's own. */
			for (size_t i = 0; i < (n + 3) / 4; i++) {
				uint32_t p = xw[i], q = uw[i];
				xw[i] = ((p & 0x7F7F7F7F) + (q & 0x7F7F7F7F)) ^ ((p ^ q) & 0x80808080);
			}
			break;
		}
		case 3:
			for (size_t ch = 0; ch < bpp; ch++) {
				unsigned a = 0;
				for (size_t i = ch; i < n; i += bpp)
					x[i] = (uint8_t)(a = (x[i] + (a + u[i]) / 2) & 0xFF);
			}
			break;
		case 4:
			for (size_t ch = 0; ch < bpp; ch++) {
				unsigned a = 0, c = 0;
				for (size_t i = ch; i < n; i += bpp) {
					unsigned b = u[i];
					x[i] = (uint8_t)(a = (x[i] + paeth((int)a, (int)b, (int)c)) & 0xFF);
					c = b;
				}
			}
			break;
		default:
			return false;
	}
	return true;
}

/* Sample i of the row, at its own depth. */
static uint16_t sample(const struct png *g, const uint8_t *x, size_t i) {
	switch (g->depth) {
		case 16:
			return pic_be16(x + i * 2);
		case 8:
			return x[i];
		default: {
			size_t bit = i * g->depth;
			return (x[bit / 8] >> (8 - g->depth - bit % 8)) & ((1u << g->depth) - 1);
		}
	}
}

static uint8_t to8(const struct png *g, uint16_t v) {
	static const uint8_t mul[9] = {0, 255, 85, 0, 17, 0, 0, 0, 1};
	return g->depth == 16 ? (uint8_t)(v >> 8) : (uint8_t)(v * mul[g->depth]);
}

static void to_rgba(struct png *g) {
	const uint8_t *x = g->cur + 1;
	if (g->depth == 8 && g->ctype == 3) {
		for (uint32_t i = 0; i < g->pw; i++)
			g->rgba[i] = g->pal[x[i]];
		return;
	}
	uint8_t *o = (uint8_t *)g->rgba;
	for (uint32_t i = 0; i < g->pw; i++, o += 4) {
		size_t s = (size_t)i * g->channels;
		switch (g->ctype) {
			case 0: {
				uint16_t v = sample(g, x, s);
				o[0] = o[1] = o[2] = to8(g, v);
				o[3] = g->has_key && v == g->key[0] ? 0 : 255;
				break;
			}
			case 2: {
				uint16_t r = sample(g, x, s), gr = sample(g, x, s + 1), b = sample(g, x, s + 2);
				o[0] = to8(g, r);
				o[1] = to8(g, gr);
				o[2] = to8(g, b);
				o[3] = g->has_key && r == g->key[0] && gr == g->key[1] && b == g->key[2] ? 0 : 255;
				break;
			}
			case 3: {
				uint16_t v = sample(g, x, s);
				memcpy(o, &g->pal[v], 4);
				break;
			}
			case 4:
				o[0] = o[1] = o[2] = to8(g, sample(g, x, s));
				o[3] = to8(g, sample(g, x, s + 1));
				break;
			default:
				for (int c = 0; c < 4; c++)
					o[c] = to8(g, sample(g, x, s + (size_t)c));
				break;
		}
	}
}

static int row_done(struct png *g) {
	if (!unfilter(g))
		return -EBADMSG;
	if (!g->interlace && g->depth == 8 && ((g->ctype == 2 && !g->has_key) || g->ctype == 6)) {
		psink_row(&g->k, g->cur + 1, g->channels);
	} else if (!g->interlace) {
		to_rgba(g);
		psink_row(&g->k, (const uint8_t *)g->rgba, 4);
	} else {
		const struct pic_sink *k = &g->k;
		to_rgba(g);
		uint32_t y = adam_sy[g->pass] + g->row * adam_dy[g->pass];
		for (uint32_t i = 0; i < g->pw; i++) {
			const uint8_t *p = (const uint8_t *)&g->rgba[i];
			uint8_t *o = g->full + ((size_t)y * g->w + adam_sx[g->pass] + i * adam_dx[g->pass]) * 3;
			uint32_t a = p[3], na = 255 - a;
			for (int c = 0; c < 3; c++)
				o[c] = (uint8_t)((p[c] * a + k->bg[c] * na + 127) / 255);
		}
	}
	uint8_t *t = g->prev;
	g->prev = g->cur;
	g->cur = t;
	g->fill = 0;
	g->rows_done++;
	if (++g->row == g->ph) {
		g->pass++;
		if (!next_pass(g))
			g->complete = true;
	}
	return psrc_progress(g->s, (unsigned)(g->rows_done * 1000 / g->rows_total)) ? 0 : -ECANCELED;
}

static int consume(struct png *g, const uint8_t *d, size_t n) {
	while (n && !g->complete) {
		size_t k = g->row_bytes - g->fill;
		if (k > n)
			k = n;
		memcpy(g->cur + g->fill, d, k);
		g->fill += k;
		d += k;
		n -= k;
		if (g->fill == g->row_bytes) {
			int ret = row_done(g);
			if (ret)
				return ret;
		}
	}
	return 0;
}

/* The next piece of image data at g->in: the rest of this IDAT, then the following ones. */
static bool refill(struct png *g) {
	g->in_len = g->in_at = 0;
	while (!g->idat_left) {
		uint8_t c[12];
		/* The CRC of the chunk before, then the next chunk's length and type. */
		if (g->idat_end || psrc_read(g->s, c, 12) != 12 || memcmp(c + 8, "IDAT", 4)) {
			g->idat_end = true;
			return false;
		}
		g->idat_left = pic_be32(c + 4);
	}
	g->in_len = psrc_take(g->s, &g->in, g->idat_left);
	g->idat_left -= (uint32_t)g->in_len;
	if (!g->in_len)
		g->idat_end = true;
	return g->in_len > 0;
}

static int inflate_all(struct png *g) {
	tinfl_decompressor *d = malloc(sizeof(*d));
	uint8_t *dict = malloc(TINFL_LZ_DICT_SIZE);
	size_t ofs = 0;
	int ret = 0;
	if (!d || !dict) {
		ret = -ENOMEM;
		goto out;
	}
	tinfl_init(d);
	while (!g->complete) {
		if (g->in_at == g->in_len)
			refill(g);
		size_t in_n = g->in_len - g->in_at, out_n = PIECE - ofs % PIECE;
		/* The ARM926's data cache takes in lines on reads only, and a byte written past it costs
		   some 20 cycles: reading each line first makes the writes hit. */
		for (size_t i = 0; i < out_n; i += CACHE_LINE)
			(void)*(volatile const uint8_t *)(dict + ofs + i);
		bool more = !g->idat_end;
		tinfl_status st = tinfl_decompress(d, g->in + g->in_at, &in_n, dict, dict + ofs, &out_n,
		        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_WINDOW_32K |
		                (more ? TINFL_FLAG_HAS_MORE_INPUT : 0));
		if (!in_n && !out_n && g->in_at == g->in_len && !more) {
			ret = psrc_error(g->s, -EBADMSG);
			break;
		}
		g->in_at += in_n;
		if ((ret = consume(g, dict + ofs, out_n)) != 0)
			break;
		ofs = (ofs + out_n) & (TINFL_LZ_DICT_SIZE - 1);
		if (g->complete)
			break;
		if (st < 0 || st == TINFL_STATUS_DONE || (st == TINFL_STATUS_NEEDS_MORE_INPUT && !more)) {
			ret = psrc_error(g->s, -EBADMSG);
			break;
		}
	}
out:
	free(d);
	free(dict);
	return ret;
}

static int header(struct png *g, const uint8_t *h) {
	static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
	g->w = pic_be32(h);
	g->h = pic_be32(h + 4);
	g->depth = h[8];
	g->ctype = h[9];
	g->interlace = h[12];
	if (g->ctype > 6 || !channels[g->ctype] || h[10] || h[11] || g->interlace > 1)
		return -EBADMSG;
	g->channels = channels[g->ctype];
	bool ok =
	        g->depth == 8 || (g->depth == 16 && g->ctype != 3) ||
	        ((g->depth == 1 || g->depth == 2 || g->depth == 4) && (g->ctype == 0 || g->ctype == 3));
	if (!ok || g->w != g->j->info.w || g->h != g->j->info.h)
		return -EBADMSG;
	g->pixel_bytes = (g->channels * g->depth + 7u) / 8u;
	return 0;
}

static int decode(struct png *g) {
	uint8_t c[8], h[13];
	bool have_header = false;
	psrc_seek(g->s, 8);
	for (;;) {
		if (psrc_read(g->s, c, 8) != 8)
			return psrc_error(g->s, -EBADMSG);
		uint32_t len = pic_be32(c);
		if (len > 0x7FFFFFFFu)
			return -EBADMSG;
		if (!have_header) {
			if (memcmp(c + 4, "IHDR", 4) || len != 13 || psrc_read(g->s, h, 13) != 13)
				return psrc_error(g->s, -EBADMSG);
			int ret = header(g, h);
			if (ret)
				return ret;
			have_header = true;
			len = 0;
		} else if (!memcmp(c + 4, "PLTE", 4)) {
			uint8_t rgb[3];
			if (len % 3 || len > 768)
				return -EBADMSG;
			g->npal = len / 3;
			for (unsigned i = 0; i < g->npal; i++) {
				if (psrc_read(g->s, rgb, 3) != 3)
					return psrc_error(g->s, -EBADMSG);
				memcpy(&g->pal[i], rgb, 3);
			}
			len = 0;
		} else if (!memcmp(c + 4, "tRNS", 4)) {
			uint8_t t[256];
			uint32_t n = len < sizeof(t) ? len : sizeof(t);
			if (psrc_read(g->s, t, n) != n)
				return psrc_error(g->s, -EBADMSG);
			if (g->ctype == 3) {
				for (uint32_t i = 0; i < n && i < 256; i++)
					((uint8_t *)&g->pal[i])[3] = t[i];
			} else if ((g->ctype == 0 && n >= 2) || (g->ctype == 2 && n >= 6)) {
				g->has_key = true;
				for (unsigned i = 0; i < (g->ctype ? 3u : 1u); i++)
					g->key[i] = pic_be16(t + i * 2);
			}
			len -= n;
		} else if (!memcmp(c + 4, "IDAT", 4)) {
			if (g->ctype == 3 && !g->npal)
				return -EBADMSG;
			if (g->interlace != ((g->j->info.flags & PIC_F_INTERLACED) != 0))
				return -EBADMSG;
			for (unsigned p = 0; p < (g->interlace ? 7u : 1u); p++)
				g->rows_total += g->interlace ? pass_size(g->w, adam_sx[p], adam_dx[p])
				                                        ? pass_size(g->h, adam_sy[p], adam_dy[p])
				                                        : 0
				                              : g->h;
			next_pass(g);
			g->idat_left = len;
			return inflate_all(g);
		} else if (!memcmp(c + 4, "IEND", 4)) {
			return -EBADMSG;
		}
		if (!psrc_skip(g->s, (uint64_t)len + 4))
			return psrc_error(g->s, -EBADMSG);
	}
}

int pic_png(struct pic_job *j) {
	struct png *g = calloc(1, sizeof(*g));
	if (!g)
		return -ENOMEM;
	g->j = j;
	g->s = j->src;
	g->s->want_ahead = true;
	/* Opaque black, for indices past the palette's end too. */
	for (unsigned i = 0; i < 256; i++)
		((uint8_t *)&g->pal[i])[3] = 255;
	/* RGBA of 16 bits, behind the filter byte in a word of its own. */
	size_t row_max = (size_t)j->info.w * 8 + 4;
	int ret = 0;
	if (j->info.flags & PIC_F_INTERLACED) {
		uint64_t px = (uint64_t)j->info.w * j->info.h;
		if (px > PIC_WHOLE_MAX_PIXELS)
			ret = -EFBIG;
		else if (!pic_room(px * 3) || !(g->full = malloc(px * 3)))
			ret = -ENOMEM;
	}
	if (!ret) {
		g->rows = calloc(2, row_max);
		g->rgba = malloc((size_t)j->info.w * 4);
		if (g->rows && g->rgba) {
			g->cur = g->rows + 3;
			g->prev = g->cur + row_max;
		} else {
			ret = -ENOMEM;
		}
	}
	if (!ret)
		ret = psink_init(&g->k, j->info.w, j->info.h, j->crop, j->tw, j->th, j->o->bg, j->p->px);
	if (!ret)
		ret = decode(g);
	if (!ret && !g->complete)
		ret = -EBADMSG;
	if (!ret && g->interlace)
		for (uint32_t y = 0; y < g->h; y++)
			psink_row(&g->k, g->full + (size_t)y * g->w * 3, 3);
	psink_free(&g->k);
	free(g->rows);
	free(g->rgba);
	free(g->full);
	free(g);
	return ret;
}
