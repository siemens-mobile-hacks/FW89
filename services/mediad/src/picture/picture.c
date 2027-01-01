/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#ifdef __NuttX__
#include <malloc.h>
#endif
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pic.h"

/* --- The source ------------------------------------------------------------------------------ */

void psrc_init(struct pic_src *s, int fd, uint64_t base, uint64_t size, const struct pic_opts *o) {
	memset(s, 0, offsetof(struct pic_src, head));
	s->buf = s->head;
	s->fd = fd;
	s->base = base;
	s->size = size;
	s->o = o;
}

/* The next piece, read while the decoder works on the one before: the card takes about as long as
   the decoder does. One of the two uses fd at a time: a piece is asked for with go and must be
   waited for with done. */
struct pic_ahead {
	pthread_t thread;
	sem_t go, done;
	bool asked, quit;
	int fd;
	uint64_t at;
	size_t want;
	ssize_t got;
	uint8_t *buf;
};

#define AHEAD_STACK 12288 /* the file systems below, and the log when a card read fails */
#define AHEAD_MIN   (2 * PSRC_CHUNK) /* left to read, for a thread to be worth it */

static void sem_get(sem_t *sem) {
	while (sem_wait(sem) != 0 && errno == EINTR)
		;
}

static void *ahead_run(void *arg) {
	struct pic_ahead *a = arg;
	for (;;) {
		sem_get(&a->go);
		if (a->quit)
			return NULL;
		a->got = pread(a->fd, a->buf, a->want, (off_t)a->at);
		sem_post(&a->done);
	}
}

static void ahead_start(struct pic_src *s) {
	struct pic_ahead *a = calloc(1, sizeof(*a));
	void *buf;
	s->want_ahead = false;
	if (!a)
		return;
	if (posix_memalign(&buf, 32, PSRC_CHUNK) != 0) {
		free(a);
		return;
	}
	a->buf = buf;
	a->fd = s->fd;
	sem_init(&a->go, 0, 0);
	sem_init(&a->done, 0, 0);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
#ifdef __NuttX__
	/* Just above the decoder, so that the next read starts as soon as it is asked for. */
	struct sched_param sp;
	int policy;
	pthread_getschedparam(pthread_self(), &policy, &sp);
	sp.sched_priority++;
	pthread_attr_setstacksize(&attr, AHEAD_STACK);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, policy);
	pthread_attr_setschedparam(&attr, &sp);
#endif
	int err = pthread_create(&a->thread, &attr, ahead_run, a);
	pthread_attr_destroy(&attr);
	if (err) {
		sem_destroy(&a->go);
		sem_destroy(&a->done);
		free(a->buf);
		free(a);
		return;
	}
	s->ahead = a;
}

/* The piece at the source's position, if it was asked for, swapped into s->big: its length or the
   read's failure; -2 if it wasn't. */
static ssize_t ahead_take(struct pic_src *s) {
	struct pic_ahead *a = s->ahead;
	if (!a || !a->asked)
		return -2;
	sem_get(&a->done);
	a->asked = false;
	if (a->at != s->base + s->pos)
		return -2;
	uint8_t *t = s->big;
	s->buf = s->big = a->buf;
	a->buf = t;
	uint64_t left = s->size - s->pos;
	return a->got > 0 && (uint64_t)a->got > left ? (ssize_t)left : a->got;
}

static void ahead_ask(struct pic_src *s) {
	uint64_t next = s->pos + s->len;
	if (next >= s->size)
		return;
	if (!s->ahead && s->want_ahead && s->size - next >= AHEAD_MIN)
		ahead_start(s);
	struct pic_ahead *a = s->ahead;
	if (!a)
		return;
	uint64_t left = s->size - next;
	a->at = s->base + next;
	a->want = PSRC_CHUNK - (size_t)(a->at % 512);
	if (left < a->want)
		a->want = (size_t)left;
	a->asked = true;
	sem_post(&a->go);
}

void psrc_free(struct pic_src *s) {
	struct pic_ahead *a = s->ahead;
	if (a) {
		if (a->asked)
			sem_get(&a->done);
		a->quit = true;
		sem_post(&a->go);
		pthread_join(a->thread, NULL);
		sem_destroy(&a->go);
		sem_destroy(&a->done);
		free(a->buf);
		free(a);
		s->ahead = NULL;
	}
	free(s->big);
	s->big = NULL;
	s->buf = s->head;
}

static bool fill(struct pic_src *s) {
	s->pos += s->len;
	s->len = s->at = 0;
	if (s->failed || s->cancelled || s->pos >= s->size)
		return false;
	size_t want = sizeof(s->head);
	if (s->pos && !s->big) {
		/* On a cache line, so that the card's DMA writes into it directly. */
		void *big;
		if (posix_memalign(&big, 32, PSRC_CHUNK) == 0)
			s->buf = s->big = big;
	}
	if (s->big)
		/* Up to a sector's end, so that the reads after it are whole sectors. */
		want = PSRC_CHUNK - (size_t)((s->base + s->pos) % 512);
	uint64_t left = s->size - s->pos;
	if (left < want)
		want = (size_t)left;
	ssize_t r = ahead_take(s);
	if (s->mem) {
		memcpy(s->buf, s->mem + s->base + s->pos, want);
		r = (ssize_t)want;
	} else if (r == -2) {
		r = pread(s->fd, s->buf, want, (off_t)(s->base + s->pos));
	}
	if (r <= 0) {
		s->failed = true;
		return false;
	}
	s->len = (uint32_t)r;
	if (s->big && !s->mem)
		ahead_ask(s);
	if (s->by_bytes && s->size)
		psrc_progress(s, (unsigned)(s->pos * 1000 / s->size));
	else if (s->looking && s->o && s->o->progress && !s->o->progress(s->o->ctx, 0))
		s->cancelled = true;
	return !s->cancelled;
}

size_t psrc_take(struct pic_src *s, const uint8_t **p, size_t max) {
	if (s->at == s->len && !fill(s))
		return 0;
	size_t n = s->len - s->at;
	if (n > max)
		n = max;
	*p = s->buf + s->at;
	s->at += (uint32_t)n;
	return n;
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

/* A source pixel is shared between the targets it lies under in steps of 1/32, or larger ones for a
   strong reduction, where a pixel's share matters less: a target's weight stays within SHARES_MAX,
   for which flush's reciprocal is good. */
#define SHARE_BITS 5
#define SHARES_MAX (1u << 20)

/* Where target pixel i of to begins in n source pixels, in steps of 1/2^bits. */
static uint32_t edge(uint32_t i, uint32_t n, uint32_t to, unsigned bits) {
	return (uint32_t)((((uint64_t)i * n << bits) + to / 2) / to);
}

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
	uint64_t area = (uint64_t)(sw / tw + 1) * (sh / th + 1);
	/* A sum of 8-bit samples per output pixel fits the uint32_t accumulators. */
	if (area > UINT32_MAX / 256)
		return -EFBIG;
	unsigned bits = SHARE_BITS;
	while (bits && area << 2 * bits > SHARES_MAX)
		bits--;
	k->sw = sw;
	k->sh = sh;
	k->tw = tw;
	k->th = th;
	k->out = out;
	k->bg[0] = (uint8_t)(bg >> 16);
	k->bg[1] = (uint8_t)(bg >> 8);
	k->bg[2] = (uint8_t)bg;
	k->bits = bits;
	k->acc = calloc((size_t)tw * 3, sizeof(*k->acc));
	k->next = calloc((size_t)tw * 3, sizeof(*k->next));
	k->cols = malloc(tw * sizeof(*k->cols));
	if (!k->acc || !k->next || !k->cols) {
		psink_free(k);
		return -ENOMEM;
	}
	uint32_t part = (1u << bits) - 1, a = 0;
	for (uint32_t x = 0; x < tw; x++) {
		uint32_t b = edge(x + 1, sw, tw, bits), first = -a & part, last = b & part;
		k->cols[x] = (struct pic_col){
		        (uint16_t)((b - a - first - last) >> bits), (uint8_t)first, (uint8_t)last};
		a = b;
	}
	k->to = edge(1, sh, th, bits);
	return 0;
}

void psink_flip(struct pic_sink *k, uint32_t sh) {
	k->flip = true;
	k->y0 = sh - k->y0 - k->sh;
}

void psink_free(struct pic_sink *k) {
	free(k->acc);
	free(k->next);
	free(k->cols);
	k->acc = k->next = NULL;
	k->cols = NULL;
}

static inline uint16_t rgb565(uint32_t r, uint32_t g, uint32_t b) {
	return (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

static uint16_t *out_row(const struct pic_sink *k, uint32_t y) {
	return k->out + (size_t)(k->flip ? k->th - 1 - y : y) * k->tw;
}

static void flush(struct pic_sink *k) {
	uint16_t *o = out_row(k, k->oy);
	uint32_t *a = k->acc;
	/* A column's width is one of two that lie a step apart. */
	uint32_t weight[2] = {0, 0}, inv[2] = {0, 0}, rows = k->to - k->from;
	for (uint32_t x = 0; x < k->tw; x++, a += 3) {
		const struct pic_col *c = &k->cols[x];
		uint32_t w = ((uint32_t)c->whole << k->bits) + c->first + c->last, n = w * rows;
		unsigned i = w & 1;
		if (weight[i] != n) {
			weight[i] = n;
			/* Within 0.07 of the quotient for n up to SHARES_MAX. */
			inv[i] = n > 1 && n <= SHARES_MAX ? UINT32_MAX / n + 1 : 0;
		}
		uint32_t half = n / 2, m = inv[i];
		if (m)
			o[x] = rgb565((uint32_t)((uint64_t)(a[0] + half) * m >> 32),
			        (uint32_t)((uint64_t)(a[1] + half) * m >> 32),
			        (uint32_t)((uint64_t)(a[2] + half) * m >> 32));
		else
			o[x] = rgb565((a[0] + half) / n, (a[1] + half) / n, (a[2] + half) / n);
	}
	a = k->acc;
	k->acc = k->next;
	k->next = memset(a, 0, (size_t)k->tw * 3 * sizeof(*a));
	k->from = k->to;
	k->oy++;
	k->to = edge(k->oy + 1, k->sh, k->th, k->bits);
}

/* An RGBA pixel over bg as 0x00BB00RR (*g: green), each (c * a + bg * (255 - a) + 127) / 255. */
static inline uint32_t over(const struct pic_sink *k, const uint8_t *px, uint32_t *g) {
	uint32_t a = px[3], na = 255 - a;
	uint32_t rb = (px[0] | (uint32_t)px[2] << 16) * a + (k->bg[0] | (uint32_t)k->bg[2] << 16) * na +
	              0x00800080;
	uint32_t gg = px[1] * a + k->bg[1] * na + 0x80;
	*g = (gg + (gg >> 8)) >> 8;
	return ((rb + ((rb >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
}

/* Adds the row to the target rows it lies under, now of its weight to the one being made and after
   to the next. A row's sums per target column are made in registers: a target's bytes are written
   once. */
static inline __attribute__((always_inline)) void add_row(
        struct pic_sink *k, const uint8_t *px, unsigned bpp, uint32_t now, uint32_t after) {
	uint32_t *a = k->acc, *next = k->next;
	unsigned bits = k->bits;
	uint32_t pr = 0, pg = 0, pb = 0; /* the pixel the target shares with the one before */
	for (const struct pic_col *c = k->cols, *end = c + k->tw; c < end; c++, a += 3, next += 3) {
		uint32_t r = 0, g = 0, b = 0;
		unsigned n = c->whole + (c->last != 0);
		uint32_t fr = pr * c->first, fg = pg * c->first, fb = pb * c->first;
		for (; n; n--, px += bpp) {
			if (bpp == 3 || px[3] == 255) {
				pr = px[0];
				pg = px[1];
				pb = px[2];
			} else {
				uint32_t rb = over(k, px, &pg);
				pr = rb & 0xFFFF;
				pb = rb >> 16;
			}
			r += pr;
			g += pg;
			b += pb;
		}
		if (c->last) {
			/* Counted whole above. */
			uint32_t less = (1u << bits) - c->last;
			fr -= pr * less;
			fg -= pg * less;
			fb -= pb * less;
		}
		r = (r << bits) + fr;
		g = (g << bits) + fg;
		b = (b << bits) + fb;
		a[0] += r * now;
		a[1] += g * now;
		a[2] += b * now;
		if (after) {
			next[0] += r * after;
			next[1] += g * after;
			next[2] += b * after;
		}
	}
}

void psink_row(struct pic_sink *k, const uint8_t *px, unsigned bpp) {
	if (k->src_y++ < k->y0 || k->y >= k->sh)
		return;
	px += (size_t)k->x0 * bpp;
	if (k->tw == k->sw && k->th == k->sh) {
		uint16_t *o = out_row(k, k->y);
		for (uint32_t x = 0; x < k->sw; x++, px += bpp) {
			if (bpp == 4 && px[3] != 255) {
				uint32_t g, rb = over(k, px, &g);
				o[x] = rgb565(rb & 0xFFFF, g, rb >> 16);
			} else {
				o[x] = rgb565(px[0], px[1], px[2]);
			}
		}
		k->y++;
		return;
	}
	uint32_t whole = 1u << k->bits, end = (k->y + 1) << k->bits;
	uint32_t after = end > k->to ? end - k->to : 0;
	if (bpp == 4)
		add_row(k, px, 4, whole - after, after);
	else
		add_row(k, px, 3, whole - after, after);
	k->y++;
	if (end >= k->to)
		flush(k);
}

/* --- Memory ---------------------------------------------------------------------------------- */

/* The reserve is room the rest of the phone keeps, not one block: on a heap cut into pieces only n
   itself must fit in one (D76). */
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
	int ret;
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
		case PIC_BMX:
			return pic_stb(j);
		case PIC_BMP:
		case PIC_TGA:
		case PIC_PNM:
			ret = pic_raw(j);
			return ret == -ENOTSUP ? pic_stb(j) : ret;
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
	if (j.src)
		psrc_init(j.src, fd, 0, size, o);
	if (!j.p || !j.src) {
		ret = -ENOMEM;
		goto fail;
	}
	j.src->mem = mem;
	if (o->flags & PIC_OPEN_PREVIEW) {
		uint8_t m[3];
		if (psrc_read(j.src, m, 3) == 3 && memcmp(m, "\xFF\xD8\xFF", 3)) {
			ret = -ENOENT;
			goto fail;
		}
		psrc_seek(j.src, 0);
	}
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
	const bool turned = (o->flags & PIC_OPEN_THUMB) && (j.info.turns & 1);
	const uint32_t max_w = turned ? o->max_h : o->max_w, max_h = turned ? o->max_w : o->max_h;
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
		pic_fit(c->w, c->h, max_w, max_h, &j.tw, &j.th);
	} else {
		pic_fit(j.info.w, j.info.h, max_w, max_h, &j.tw, &j.th);
	}
	j.p->info = j.info;
	j.p->w = j.tw;
	j.p->h = j.th;
	size_t bytes = (size_t)j.tw * j.th * sizeof(*j.p->px);
	if (j.info.format == PIC_BMX) {
		if ((uint64_t)j.info.w * j.info.h * 4 > PIC_WHOLE_MAX_PIXELS) {
			ret = -EFBIG;
			goto fail;
		}
		bytes *= 4;
		j.p->delay_ms = 250;
	}
	j.p->px = malloc(bytes);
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
		psrc_free(j.src);
		free(j.src);
		if (fd >= 0)
			close(fd);
	}
	*out = j.p;
	return 0;

fail:
	if (j.src)
		psrc_free(j.src);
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
	if (p->info.format == PIC_BMX) {
		p->px -= (size_t)p->w * p->h * p->frame;
		p->frame = (p->frame + 1) % 4;
		p->px += (size_t)p->w * p->h * p->frame;
		return 0;
	}
	return p->priv ? pic_gif_next(p) : 0;
}

void pic_close(struct pic *p) {
	if (!p)
		return;
	if (p->priv)
		pic_gif_close(p);
	if (p->info.format == PIC_BMX)
		p->px -= (size_t)p->w * p->h * p->frame;
	free(p->px);
	free(p);
}
