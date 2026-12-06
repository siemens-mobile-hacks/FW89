/* SPDX-License-Identifier: MIT */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"
#include "lodepng.h"
#include "safefile/safefile.h"
#include "tjpgd.h"

#define JPEG_POOL 5120
/* A bucket of the accumulator sums at most 16 x 16 pixels of 8 bits in a uint16_t. */
#define MAX_BUCKET_EDGE 16

/* lodepng allocates through mediad's counted allocator. */
void *lodepng_malloc(size_t size) {
	return md_alloc(size);
}
void *lodepng_realloc(void *ptr, size_t new_size) {
	return md_realloc(ptr, new_size);
}
void lodepng_free(void *ptr) {
	md_free(ptr);
}

/* Area averaging of a centre-cropped S x S square into a G x G grid. */
struct acc {
	uint32_t ox, oy, s, g;
	uint16_t *sum; /* G * G * 3 */
	uint8_t *cnt;  /* G: source pixels per grid column (= per row) */
	uint32_t bg;
};

static int acc_init(struct acc *a, uint32_t w, uint32_t h, uint32_t target) {
	a->s = w < h ? w : h;
	a->ox = (w - a->s) / 2;
	a->oy = (h - a->s) / 2;
	a->g = a->s < target ? a->s : target;
	if (a->s == 0)
		return MDT_ERR_DECODE;
	if ((a->s + a->g - 1) / a->g > MAX_BUCKET_EDGE)
		return MDT_ERR_TOO_BIG;
	a->sum = md_calloc((size_t)a->g * a->g * 3, sizeof(uint16_t));
	a->cnt = md_calloc(a->g, 1);
	if (!a->sum || !a->cnt)
		return MDT_ERR_NOMEM;
	for (uint32_t i = 0; i < a->s; i++)
		a->cnt[(uint64_t)i * a->g / a->s]++;
	return MDT_OK;
}

static void acc_free(struct acc *a) {
	md_free(a->sum);
	md_free(a->cnt);
	a->sum = NULL;
	a->cnt = NULL;
}

static inline void acc_put(struct acc *a, uint32_t x, uint32_t y, const uint8_t *rgb) {
	if (x < a->ox || y < a->oy || x >= a->ox + a->s || y >= a->oy + a->s)
		return;
	uint32_t gx = (uint32_t)((uint64_t)(x - a->ox) * a->g / a->s);
	uint32_t gy = (uint32_t)((uint64_t)(y - a->oy) * a->g / a->s);
	uint16_t *p = a->sum + ((size_t)gy * a->g + gx) * 3;
	p[0] = (uint16_t)(p[0] + rgb[0]);
	p[1] = (uint16_t)(p[1] + rgb[1]);
	p[2] = (uint16_t)(p[2] + rgb[2]);
}

/* Average colour of grid cell (x, y). */
static void acc_px(const struct acc *a, uint32_t x, uint32_t y, uint8_t rgb[3]) {
	const uint16_t *p = a->sum + ((size_t)y * a->g + x) * 3;
	uint32_t n = (uint32_t)a->cnt[x] * a->cnt[y];

	for (int c = 0; c < 3; c++)
		rgb[c] = (uint8_t)((p[c] + n / 2) / n);
}

static uint16_t rgb565(const uint8_t *p) {
	return (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
}

/* Scales the G x G grid to t x t RGB565: area average down, nearest up. */
static void emit(const struct acc *a, uint32_t t, uint16_t *out) {
	uint32_t g = a->g;
	uint8_t px[3];

	if (t >= g) {
		for (uint32_t y = 0; y < t; y++) {
			for (uint32_t x = 0; x < t; x++) {
				acc_px(a, x * g / t, y * g / t, px);
				out[y * t + x] = rgb565(px);
			}
		}
		return;
	}
	for (uint32_t ty = 0; ty < t; ty++) {
		uint32_t y0 = ty * g / t, y1 = (ty + 1) * g / t;
		for (uint32_t tx = 0; tx < t; tx++) {
			uint32_t x0 = tx * g / t, x1 = (tx + 1) * g / t, s[3] = {0, 0, 0}, n = 0;
			for (uint32_t y = y0; y < y1; y++) {
				for (uint32_t x = x0; x < x1; x++) {
					acc_px(a, x, y, px);
					s[0] += px[0];
					s[1] += px[1];
					s[2] += px[2];
					n++;
				}
			}
			for (int c = 0; c < 3; c++)
				px[c] = (uint8_t)((s[c] + n / 2) / n);
			out[ty * t + tx] = rgb565(px);
		}
	}
}

size_t md_thumb_pixels(const struct md_thumb_cfg *cfg) {
	size_t n = 0;

	for (int i = 0; i < MDT_SIZES; i++)
		n += (size_t)cfg->sizes[i] * cfg->sizes[i];
	return n;
}

static uint16_t largest(const struct md_thumb_cfg *cfg) {
	uint16_t t = 0;

	for (int i = 0; i < MDT_SIZES; i++)
		if (cfg->sizes[i] > t)
			t = cfg->sizes[i];
	return t;
}

static int finish(const struct md_thumb_cfg *cfg, struct acc *a, uint16_t *out) {
	for (int i = 0; i < MDT_SIZES; i++) {
		emit(a, cfg->sizes[i], out);
		out += (size_t)cfg->sizes[i] * cfg->sizes[i];
	}
	return MDT_OK;
}

/* JPEG */

struct jctx {
	md_read_fn read;
	void *ctx;
	struct acc acc;
	bool failed;
};

static size_t j_in(JDEC *jd, uint8_t *buf, size_t n) {
	struct jctx *j = jd->device;
	uint8_t skip[256];
	size_t done = 0;

	while (done < n) {
		size_t k = n - done;
		uint8_t *dst = buf ? buf + done : skip;
		if (!buf && k > sizeof(skip))
			k = sizeof(skip);
		long r = j->read(j->ctx, dst, k);
		if (r <= 0) {
			j->failed = r < 0;
			break;
		}
		done += (size_t)r;
	}
	return done;
}

static int j_out(JDEC *jd, void *bitmap, JRECT *rect) {
	struct jctx *j = jd->device;
	const uint8_t *p = bitmap;

	for (uint32_t y = rect->top; y <= rect->bottom; y++)
		for (uint32_t x = rect->left; x <= rect->right; x++, p += 3)
			acc_put(&j->acc, x, y, p);
	return 1;
}

static int decode_jpeg(const struct md_thumb_cfg *cfg, md_read_fn read, void *ctx, uint16_t *out) {
	struct jctx j;
	JDEC jd;
	void *pool = md_alloc(JPEG_POOL);
	uint16_t t = largest(cfg);
	uint8_t scale = 0;
	int ret;

	memset(&j, 0, sizeof(j));
	j.read = read;
	j.ctx = ctx;
	if (!pool)
		return MDT_ERR_NOMEM;
	if (jd_prepare(&jd, j_in, pool, JPEG_POOL, &j) != JDR_OK) {
		md_free(pool);
		return j.failed ? MDT_ERR_IO : MDT_ERR_DECODE;
	}
	uint32_t w = jd.width, h = jd.height, edge = w < h ? w : h;
	while (scale < 3 && (edge >> (scale + 1)) >= t)
		scale++;
	w >>= scale;
	h >>= scale;
	if ((uint64_t)w * h > cfg->jpeg_max_pixels) {
		md_free(pool);
		return MDT_ERR_TOO_BIG;
	}
	ret = acc_init(&j.acc, w, h, t);
	if (ret == MDT_OK) {
		JRESULT r = jd_decomp(&jd, j_out, scale);
		if (r != JDR_OK)
			ret = j.failed ? MDT_ERR_IO : MDT_ERR_DECODE;
		else
			ret = finish(cfg, &j.acc, out);
	}
	acc_free(&j.acc);
	md_free(pool);
	return ret;
}

/* PNG: lodepng needs the whole file and decodes the whole image, so both are limited. The peak
 * is the file plus the inflated scanlines plus the decoded image. */
static uint32_t be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* Reads the whole file, after checking the size in its IHDR chunk (bytes 16-23) against the
 * pixel limit. */
static int read_png(const struct md_thumb_cfg *cfg, size_t size, md_read_fn read, void *ctx,
        uint8_t **data, size_t *len) {
	uint8_t head[24];
	size_t cap = size ? size : 64 * 1024;
	uint8_t *in;

	*len = 0;
	while (*len < sizeof(head)) {
		long r = read(ctx, head + *len, sizeof(head) - *len);
		if (r < 0)
			return MDT_ERR_IO;
		if (r == 0)
			return MDT_ERR_DECODE;
		*len += (size_t)r;
	}
	if (memcmp(head, "\x89PNG\r\n\x1a\n", 8) != 0 || memcmp(head + 12, "IHDR", 4) != 0)
		return MDT_ERR_DECODE;
	if ((uint64_t)be32(head + 16) * be32(head + 20) > cfg->png_max_pixels)
		return MDT_ERR_TOO_BIG;
	if (cap > cfg->max_input)
		return MDT_ERR_TOO_BIG;
	if (cap < sizeof(head))
		cap = sizeof(head);
	if (!(in = md_alloc(cap)))
		return MDT_ERR_NOMEM;
	memcpy(in, head, sizeof(head));
	for (;;) {
		if (*len == cap) {
			uint8_t probe;
			if (size && read(ctx, &probe, 1) == 0)
				break;
			if (size || cap >= cfg->max_input) {
				md_free(in);
				return MDT_ERR_TOO_BIG;
			}
			cap = cap * 2 < cfg->max_input ? cap * 2 : cfg->max_input;
			uint8_t *n = md_realloc(in, cap);
			if (!n) {
				md_free(in);
				return MDT_ERR_NOMEM;
			}
			in = n;
		}
		long r = read(ctx, in + *len, cap - *len);
		if (r < 0) {
			md_free(in);
			return MDT_ERR_IO;
		}
		if (r == 0)
			break;
		*len += (size_t)r;
	}
	*data = in;
	return MDT_OK;
}

static int decode_png(
        const struct md_thumb_cfg *cfg, size_t size, md_read_fn read, void *ctx, uint16_t *out) {
	uint8_t *in, *img = NULL;
	size_t len;
	unsigned w, h, err, bpp;
	LodePNGState st;
	struct acc a;
	int ret;

	memset(&a, 0, sizeof(a));
	if ((ret = read_png(cfg, size, read, ctx, &in, &len)) != MDT_OK)
		return ret;
	lodepng_state_init(&st);
	err = lodepng_inspect(&w, &h, &st, in, len);
	if (err || (uint64_t)w * h > cfg->png_max_pixels || w == 0 || h == 0) {
		lodepng_state_cleanup(&st);
		md_free(in);
		return err ? MDT_ERR_DECODE : MDT_ERR_TOO_BIG;
	}
	/* RGB unless the picture can be transparent: a quarter less memory. */
	bpp = lodepng_can_have_alpha(&st.info_png.color) ? 4 : 3;
	st.info_raw.colortype = bpp == 4 ? LCT_RGBA : LCT_RGB;
	st.info_raw.bitdepth = 8;
	st.decoder.zlibsettings.max_output_size = (size_t)(w * 8 + 1) * h + 1024;
	err = lodepng_decode(&img, &w, &h, &st, in, len);
	lodepng_state_cleanup(&st);
	md_free(in);
	if (err) {
		lodepng_free(img);
		return MDT_ERR_DECODE;
	}
	ret = acc_init(&a, w, h, largest(cfg));
	if (ret == MDT_OK) {
		uint8_t bg[3] = {(uint8_t)(cfg->bg >> 16), (uint8_t)(cfg->bg >> 8), (uint8_t)cfg->bg};
		for (uint32_t y = 0; y < h; y++) {
			for (uint32_t x = 0; x < w; x++) {
				const uint8_t *p = img + ((size_t)y * w + x) * bpp;
				uint8_t rgb[3];
				uint32_t alpha = bpp == 4 ? p[3] : 255;
				for (int c = 0; c < 3; c++)
					rgb[c] = (uint8_t)((p[c] * alpha + bg[c] * (255 - alpha) + 127) / 255);
				acc_put(&a, x, y, rgb);
			}
		}
		ret = finish(cfg, &a, out);
	}
	acc_free(&a);
	lodepng_free(img);
	return ret;
}

int md_thumb_decode(const struct md_thumb_cfg *cfg, int mime, size_t size, md_read_fn read,
        void *ctx, uint16_t *out) {
	if (mime == TAGS_MIME_JPEG)
		return decode_jpeg(cfg, read, ctx, out);
	if (mime == TAGS_MIME_PNG)
		return decode_png(cfg, size, read, ctx, out);
	return MDT_ERR_DECODE;
}

/* The pack */

static size_t record_pixels(const uint16_t sizes[MDT_SIZES], uint32_t mask) {
	size_t n = 0;

	for (int i = 0; i < MDT_SIZES; i++)
		if (mask & (1u << i))
			n += (size_t)sizes[i] * sizes[i];
	return n;
}

static int cmp_entry(const void *x, const void *y) {
	const struct mdt_entry *a = x, *b = y;
	return a->key < b->key ? -1 : a->key > b->key;
}

int mdt_open(struct mdt *t, const char *path) {
	struct mdt_file_header h;
	struct stat st;
	uint64_t pos;
	uint32_t cap = 0;

	memset(t, 0, sizeof(*t));
	t->fd = open(path, O_RDONLY);
	if (t->fd < 0)
		return MDT_OK;
	if (fstat(t->fd, &st) != 0 || pread(t->fd, &h, sizeof(h), 0) != (ssize_t)sizeof(h) ||
	        memcmp(h.magic, MDT_MAGIC, sizeof(MDT_MAGIC)) != 0 || h.version != MDT_VERSION) {
		mdt_close(t);
		return MDT_ERR_FORMAT;
	}
	memcpy(t->sizes, h.sizes, sizeof(t->sizes));
	t->file_size = (uint64_t)st.st_size;
	for (pos = sizeof(h); pos + sizeof(struct mdt_record) <= t->file_size;) {
		struct mdt_record r;
		if (pread(t->fd, &r, sizeof(r), (off_t)pos) != (ssize_t)sizeof(r) ||
		        r.magic != MDT_RECORD_MAGIC || r.key == 0 || r.mask >= (1u << MDT_SIZES))
			break;
		uint64_t next = pos + sizeof(r) + record_pixels(t->sizes, r.mask) * 2;
		if (next > t->file_size || pos > UINT32_MAX)
			break;
		if (t->n == cap) {
			cap = cap ? cap * 2 : 64;
			struct mdt_entry *e = md_realloc(t->e, cap * sizeof(*e));
			if (!e) {
				mdt_close(t);
				return MDT_ERR_NOMEM;
			}
			t->e = e;
		}
		t->e[t->n].key = r.key;
		t->e[t->n].off = (uint32_t)pos;
		t->e[t->n].mask = r.mask;
		t->n++;
		pos = next;
	}
	if (t->n)
		qsort(t->e, t->n, sizeof(*t->e), cmp_entry);
	return MDT_OK;
}

void mdt_close(struct mdt *t) {
	if (t->fd >= 0)
		close(t->fd);
	md_free(t->e);
	memset(t, 0, sizeof(*t));
	t->fd = -1;
}

static const struct mdt_entry *find(const struct mdt *t, uint32_t key) {
	uint32_t lo = 0, hi = t->n;

	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		if (t->e[mid].key < key)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo < t->n && t->e[lo].key == key ? &t->e[lo] : NULL;
}

uint32_t mdt_mask(const struct mdt *t, uint32_t key) {
	const struct mdt_entry *e = find(t, key);
	return e ? e->mask : 0;
}

int mdt_get(struct mdt *t, uint32_t key, unsigned size, uint16_t *px, size_t cap_px) {
	const struct mdt_entry *e = find(t, key);

	if (!e || size >= MDT_SIZES || !(e->mask & (1u << size)))
		return MDT_ERR_MISSING;
	size_t edge = t->sizes[size], n = edge * edge;
	if (n > cap_px)
		return MDT_ERR_TOO_BIG;
	uint64_t off = e->off + sizeof(struct mdt_record) +
	               record_pixels(t->sizes, e->mask & ((1u << size) - 1)) * 2;
	if (pread(t->fd, px, n * 2, (off_t)off) != (ssize_t)(n * 2))
		return MDT_ERR_IO;
	return (int)edge;
}

static bool kept(const uint32_t *keep, uint32_t n, uint32_t key) {
	uint32_t lo = 0, hi = n;

	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		if (keep[mid] < key)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo < n && keep[lo] == key;
}

uint64_t mdt_garbage(const struct mdt *t, const uint32_t *keep, uint32_t n) {
	uint64_t g = 0;

	for (uint32_t i = 0; i < t->n; i++) {
		if (!kept(keep, n, t->e[i].key))
			g += sizeof(struct mdt_record) + record_pixels(t->sizes, t->e[i].mask) * 2;
	}
	return g;
}

static bool write_all(int fd, const void *p, size_t n) {
	const uint8_t *b = p;

	while (n > 0) {
		ssize_t k = write(fd, b, n);
		if (k <= 0)
			return false;
		b += k;
		n -= (size_t)k;
	}
	return true;
}

int mdt_append(const char *path, const uint16_t sizes[MDT_SIZES], uint32_t key,
        const uint16_t *pixels, size_t n_pixels) {
	struct mdt_record r = {MDT_RECORD_MAGIC, key, 0};
	struct stat st;
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
	bool ok;

	if (fd < 0)
		return MDT_ERR_IO;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return MDT_ERR_IO;
	}
	if (st.st_size == 0) {
		struct mdt_file_header h;
		memset(&h, 0, sizeof(h));
		memcpy(h.magic, MDT_MAGIC, sizeof(MDT_MAGIC));
		h.version = MDT_VERSION;
		memcpy(h.sizes, sizes, sizeof(h.sizes));
		if (!write_all(fd, &h, sizeof(h))) {
			close(fd);
			return MDT_ERR_IO;
		}
	}
	/* The sizes present, smallest index first, are the leading ones that fit n_pixels. */
	size_t n = 0;
	for (int i = 0; i < MDT_SIZES; i++) {
		size_t k = (size_t)sizes[i] * sizes[i];
		if (n + k > n_pixels)
			break;
		r.mask |= 1u << i;
		n += k;
	}
	ok = write_all(fd, &r, sizeof(r)) && write_all(fd, pixels, n * 2);
	ok = close(fd) == 0 && ok;
	return ok ? MDT_OK : MDT_ERR_IO;
}

int mdt_compact(const char *path, const uint32_t *keep, uint32_t n) {
	struct mdt t;
	struct safefile f;
	struct mdt_file_header h;
	uint8_t buf[2048];
	int ret;

	if ((ret = mdt_open(&t, path)) != MDT_OK)
		return ret;
	if (t.fd < 0)
		return MDT_OK;
	if (safefile_begin(&f, path) < 0) {
		mdt_close(&t);
		return MDT_ERR_IO;
	}
	memset(&h, 0, sizeof(h));
	memcpy(h.magic, MDT_MAGIC, sizeof(MDT_MAGIC));
	h.version = MDT_VERSION;
	memcpy(h.sizes, t.sizes, sizeof(h.sizes));
	if (!write_all(f.fd, &h, sizeof(h)))
		ret = MDT_ERR_IO;
	for (uint32_t i = 0; i < t.n && ret == MDT_OK; i++) {
		if (!kept(keep, n, t.e[i].key))
			continue;
		uint64_t left = sizeof(struct mdt_record) + record_pixels(t.sizes, t.e[i].mask) * 2;
		uint64_t off = t.e[i].off;
		while (left > 0 && ret == MDT_OK) {
			size_t k = left < sizeof(buf) ? (size_t)left : sizeof(buf);
			if (pread(t.fd, buf, k, (off_t)off) != (ssize_t)k || !write_all(f.fd, buf, k))
				ret = MDT_ERR_IO;
			off += k;
			left -= k;
		}
	}
	mdt_close(&t);
	if (ret != MDT_OK) {
		safefile_abort(&f);
		return ret;
	}
	return safefile_commit(&f) == 0 ? MDT_OK : MDT_ERR_IO;
}

bool mdt_complete(const char *path) {
	struct mdt t;
	uint64_t end = sizeof(struct mdt_file_header);

	if (mdt_open(&t, path) != MDT_OK || t.fd < 0)
		return false;
	for (uint32_t i = 0; i < t.n; i++) {
		uint64_t e =
		        t.e[i].off + sizeof(struct mdt_record) + record_pixels(t.sizes, t.e[i].mask) * 2;
		if (e > end)
			end = e;
	}
	bool ok = end == t.file_size;
	mdt_close(&t);
	return ok;
}
