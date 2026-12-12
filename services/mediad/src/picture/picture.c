/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#ifdef __NuttX__
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pic.h"

/* --- The source ------------------------------------------------------------------------------ */

void psrc_init(struct pic_src *s, int fd, uint64_t base, uint64_t size, const struct pic_opts *o) {
	memset(s, 0, offsetof(struct pic_src, buf));
	s->fd = fd;
	s->base = base;
	s->size = size;
	s->o = o;
}

static bool fill(struct pic_src *s) {
	s->pos += s->len;
	s->len = s->at = 0;
	if (s->failed || s->cancelled || s->pos >= s->size)
		return false;
	uint64_t left = s->size - s->pos;
	size_t want = left < sizeof(s->buf) ? (size_t)left : sizeof(s->buf);
	ssize_t r = s->mem ? (ssize_t)want : pread(s->fd, s->buf, want, (off_t)(s->base + s->pos));
	if (s->mem)
		memcpy(s->buf, s->mem + s->base + s->pos, want);
	if (r <= 0) {
		s->failed = true;
		return false;
	}
	s->len = (uint32_t)r;
	if (s->by_bytes && s->size)
		psrc_progress(s, (unsigned)(s->pos * 1000 / s->size));
	return !s->cancelled;
}

size_t psrc_read(struct pic_src *s, void *dst, size_t n) {
	uint8_t *d = dst;
	size_t done = 0;
	while (done < n) {
		if (s->at == s->len && !fill(s))
			break;
		size_t k = s->len - s->at;
		if (k > n - done)
			k = n - done;
		memcpy(d + done, s->buf + s->at, k);
		s->at += (uint32_t)k;
		done += k;
	}
	return done;
}

int psrc_byte(struct pic_src *s) {
	if (s->at == s->len && !fill(s))
		return -1;
	return s->buf[s->at++];
}

uint64_t psrc_tell(const struct pic_src *s) {
	return s->pos + s->at;
}

bool psrc_seek(struct pic_src *s, uint64_t pos) {
	if (pos >= s->pos && pos <= s->pos + s->len) {
		s->at = (uint32_t)(pos - s->pos);
		return true;
	}
	if (pos > s->size)
		return false;
	s->pos = pos;
	s->len = s->at = 0;
	return true;
}

bool psrc_skip(struct pic_src *s, uint64_t n) {
	uint64_t to = psrc_tell(s) + n;
	return to <= s->size && psrc_seek(s, to);
}

bool psrc_progress(struct pic_src *s, unsigned permille) {
	if (s->cancelled)
		return false;
	if (permille > 1000)
		permille = 1000;
	if (s->o && s->o->progress && (permille >= s->shown + 10 || permille < s->shown)) {
		s->shown = permille;
		if (!s->o->progress(s->o->ctx, permille))
			s->cancelled = true;
	}
	return !s->cancelled;
}

int psrc_error(const struct pic_src *s, int bad) {
	return s->cancelled ? -ECANCELED : s->failed ? -EIO : bad;
}

/* --- The scaler ----------------------------------------------------------------------------- */

int psink_init(struct pic_sink *k, uint32_t sw, uint32_t sh, const struct pic_rect *crop,
        uint32_t tw, uint32_t th, uint32_t bg, uint16_t *out) {
	memset(k, 0, sizeof(*k));
	if (crop) {
		if (crop->x >= sw || crop->y >= sh || !crop->w || !crop->h)
			return -EINVAL;
		k->x0 = crop->x;
		k->y0 = crop->y;
		sw = crop->w < sw - crop->x ? crop->w : sw - crop->x;
		sh = crop->h < sh - crop->y ? crop->h : sh - crop->y;
	}
	if (!sw || !sh || !tw || !th || tw > sw || th > sh || tw > 0xFFFF || sw > PIC_MAX_SIDE)
		return -EINVAL;
	/* A sum of 8-bit samples per output pixel fits the uint32_t accumulators. */
	if ((uint64_t)(sw / tw + 1) * (sh / th + 1) * 255 > UINT32_MAX)
		return -EFBIG;
	k->sw = sw;
	k->sh = sh;
	k->tw = tw;
	k->th = th;
	k->out = out;
	k->bg[0] = (uint8_t)(bg >> 16);
	k->bg[1] = (uint8_t)(bg >> 8);
	k->bg[2] = (uint8_t)bg;
	k->acc = calloc((size_t)tw * 3, sizeof(*k->acc));
	k->xmap = malloc((size_t)sw * sizeof(*k->xmap));
	k->cx = calloc(tw, sizeof(*k->cx));
	if (!k->acc || !k->xmap || !k->cx) {
		psink_free(k);
		return -ENOMEM;
	}
	for (uint32_t x = 0; x < sw; x++) {
		k->xmap[x] = (uint16_t)((uint64_t)x * tw / sw);
		k->cx[k->xmap[x]]++;
	}
	return 0;
}

void psink_free(struct pic_sink *k) {
	free(k->acc);
	free(k->xmap);
	free(k->cx);
	k->acc = NULL;
	k->xmap = k->cx = NULL;
}

static inline uint16_t rgb565(uint32_t r, uint32_t g, uint32_t b) {
	return (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

static void flush(struct pic_sink *k) {
	uint16_t *o = k->out + (size_t)k->oy * k->tw;
	for (uint32_t x = 0; x < k->tw; x++) {
		uint32_t n = k->cx[x] * k->rows, *a = k->acc + x * 3;
		o[x] = rgb565((a[0] + n / 2) / n, (a[1] + n / 2) / n, (a[2] + n / 2) / n);
	}
	memset(k->acc, 0, (size_t)k->tw * 3 * sizeof(*k->acc));
	k->rows = 0;
}

void psink_row(struct pic_sink *k, const uint8_t *px, unsigned bpp) {
	if (k->src_y++ < k->y0 || k->y >= k->sh)
		return;
	px += (size_t)k->x0 * bpp;
	uint32_t oy = (uint32_t)((uint64_t)k->y * k->th / k->sh);
	if (k->tw == k->sw && k->th == k->sh) {
		uint16_t *o = k->out + (size_t)k->y * k->tw;
		for (uint32_t x = 0; x < k->sw; x++, px += bpp) {
			if (bpp == 4 && px[3] != 255) {
				uint32_t a = px[3], na = 255 - a;
				o[x] = rgb565((px[0] * a + k->bg[0] * na + 127) / 255,
				        (px[1] * a + k->bg[1] * na + 127) / 255,
				        (px[2] * a + k->bg[2] * na + 127) / 255);
			} else {
				o[x] = rgb565(px[0], px[1], px[2]);
			}
		}
		k->y++;
		return;
	}
	k->oy = oy;
	for (uint32_t x = 0; x < k->sw; x++, px += bpp) {
		uint32_t *a = k->acc + k->xmap[x] * 3;
		if (bpp == 4 && px[3] != 255) {
			uint32_t al = px[3], na = 255 - al;
			a[0] += (px[0] * al + k->bg[0] * na + 127) / 255;
			a[1] += (px[1] * al + k->bg[1] * na + 127) / 255;
			a[2] += (px[2] * al + k->bg[2] * na + 127) / 255;
		} else {
			a[0] += px[0];
			a[1] += px[1];
			a[2] += px[2];
		}
	}
	k->rows++;
	k->y++;
	if (k->y == k->sh || (uint32_t)((uint64_t)k->y * k->th / k->sh) != oy)
		flush(k);
}

/* --- Memory ---------------------------------------------------------------------------------- */

/* The reserve is room the rest of the phone keeps, not one block: on a heap cut into pieces only n
   itself must fit in one (D76 amended 2026-12-11). */
bool pic_room(uint64_t n) {
	if (n > SIZE_MAX - PIC_RESERVE)
		return false;
#ifdef __NuttX__
	struct mallinfo m = mallinfo();
	return (uint64_t)m.fordblks >= n + PIC_RESERVE && (uint64_t)m.mxordblk >= n;
#endif
	void *p = malloc((size_t)n + PIC_RESERVE);
	free(p);
	return p != NULL;
}

void pic_fit(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h, uint32_t *tw, uint32_t *th) {
	*tw = w;
	*th = h;
	if (!w || !h || !max_w || !max_h)
		return;
	if ((uint64_t)w * max_h > (uint64_t)h * max_w) {
		if (w > max_w) {
			*tw = max_w;
			*th = (uint32_t)(((uint64_t)h * max_w + w / 2) / w);
		}
	} else if (h > max_h) {
		*th = max_h;
		*tw = (uint32_t)(((uint64_t)w * max_h + h / 2) / h);
	}
	if (!*tw)
		*tw = 1;
	if (!*th)
		*th = 1;
}

/* --- Opening a picture ----------------------------------------------------------------------- */

static int decode(struct pic_job *j) {
	switch (j->info.format) {
		case PIC_JPEG:
			return pic_jpeg(j);
		case PIC_PNG:
			return pic_png(j);
		case PIC_GIF:
			return pic_gif_open(j);
		case PIC_WEBP:
			return pic_webp(j);
		case PIC_WBMP:
			return pic_wbmp(j);
		case PIC_ICO:
			return pic_ico(j);
		case PIC_BMP:
		case PIC_TGA:
		case PIC_PNM:
			return pic_stb(j);
		default:
			return -EINVAL;
	}
}

/* Decodes from fd (closed here unless an animation keeps it), or mem when fd is -1. */
static int open_src(int fd, const uint8_t *mem, uint64_t size, const char *name,
        const struct pic_opts *o, struct pic **out) {
	struct pic_job j;
	int ret;

	memset(&j, 0, sizeof(j));
	j.o = o;
	j.p = calloc(1, sizeof(*j.p));
	j.src = malloc(sizeof(*j.src));
	if (!j.p || !j.src) {
		ret = -ENOMEM;
		goto fail;
	}
	psrc_init(j.src, fd, 0, size, o);
	j.src->mem = mem;
	if ((ret = pic_probe_src(j.src, name, &j.info, &j.ex)) != 0)
		goto fail;
	if (j.info.flags & PIC_F_UNSUPPORTED) {
		ret = -ENOTSUP;
		goto fail;
	}
	if (j.info.w > PIC_MAX_SIDE || j.info.h > PIC_MAX_SIDE ||
	        (uint64_t)j.info.w * j.info.h > PIC_STREAM_MAX_PIXELS) {
		ret = -EFBIG;
		goto fail;
	}
	if ((o->flags & PIC_OPEN_PREVIEW) && j.info.format != PIC_JPEG) {
		ret = -ENOENT;
		goto fail;
	}
	if (o->crop.w && o->crop.h) {
		struct pic_rect *c = &j.crop_at;
		if (o->crop.x >= j.info.w || o->crop.y >= j.info.h) {
			ret = -EINVAL;
			goto fail;
		}
		c->x = o->crop.x;
		c->y = o->crop.y;
		c->w = o->crop.w < j.info.w - c->x ? o->crop.w : j.info.w - c->x;
		c->h = o->crop.h < j.info.h - c->y ? o->crop.h : j.info.h - c->y;
		j.crop = c;
		pic_fit(c->w, c->h, o->max_w, o->max_h, &j.tw, &j.th);
	} else {
		pic_fit(j.info.w, j.info.h, o->max_w, o->max_h, &j.tw, &j.th);
	}
	j.p->info = j.info;
	j.p->w = j.tw;
	j.p->h = j.th;
	j.p->px = malloc((size_t)j.tw * j.th * sizeof(*j.p->px));
	if (!j.p->px) {
		ret = -ENOMEM;
		goto fail;
	}
	psrc_seek(j.src, 0);
	ret = decode(&j);
	if (ret != 0)
		goto fail;
	psrc_progress(j.src, 1000);
	if (!j.p->priv) {
		if (fd >= 0)
			close(fd);
		free(j.src);
	}
	*out = j.p;
	return 0;

fail:
	if (j.p && j.p->priv) {
		/* It holds the file and the source. */
		pic_gif_close(j.p);
		j.src = NULL;
	} else if (fd >= 0) {
		close(fd);
	}
	if (j.p)
		free(j.p->px);
	free(j.p);
	free(j.src);
	return ret;
}

int pic_open(const char *path, const struct pic_opts *o, struct pic **out) {
	struct stat st;

	*out = NULL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return errno == ENOENT || errno == ENOTDIR ? -ENOENT : -EIO;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return -EIO;
	}
	return open_src(fd, NULL, (uint64_t)st.st_size, path, o, out);
}

int pic_open_mem(const void *data, size_t len, const struct pic_opts *o, struct pic **out) {
	*out = NULL;
	if (!data || !len)
		return -EINVAL;
	return open_src(-1, data, len, NULL, o, out);
}

int pic_next(struct pic *p) {
	return p->priv ? pic_gif_next(p) : 0;
}

void pic_close(struct pic *p) {
	if (!p)
		return;
	if (p->priv)
		pic_gif_close(p);
	free(p->px);
	free(p);
}
