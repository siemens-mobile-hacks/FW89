/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"
#include "mediad/image.h"
#include "mediad/picture.h"
#include "lodepng.h"
#include "fw89_jpeg.h"
#include "safefile/safefile.h"

/* The heap a cover's JPEG decode may take: a progressive one's coefficients up to about
   700 x 700 (4:2:0). */
#define JPEG_HEAP (1536u * 1024u)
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

/* Area averaging of a centre-cropped CW x CH rectangle (the target's aspect) into a GW x GH
   grid, at most the target's size. */
struct acc {
	uint32_t ox, oy, cw, ch, gw, gh;
	uint16_t *sum;    /* GW * GH * 3 */
	uint8_t *cx, *cy; /* source pixels per grid column, per grid row */
};

/* The centred crop of a w x h picture to the aspect of tw x th. */
static void crop(uint32_t w, uint32_t h, uint32_t tw, uint32_t th, uint32_t *cw, uint32_t *ch) {
	if ((uint64_t)w * th > (uint64_t)h * tw) {
		*ch = h;
		*cw = (uint32_t)((uint64_t)h * tw / th);
	} else {
		*cw = w;
		*ch = (uint32_t)((uint64_t)w * th / tw);
	}
}

static int acc_init(struct acc *a, uint32_t w, uint32_t h, uint32_t tw, uint32_t th) {
	crop(w, h, tw, th, &a->cw, &a->ch);
	a->ox = (w - a->cw) / 2;
	a->oy = (h - a->ch) / 2;
	a->gw = a->cw < tw ? a->cw : tw;
	a->gh = a->ch < th ? a->ch : th;
	if (a->cw == 0 || a->ch == 0)
		return MDT_ERR_DECODE;
	if ((a->cw + a->gw - 1) / a->gw > MAX_BUCKET_EDGE ||
	        (a->ch + a->gh - 1) / a->gh > MAX_BUCKET_EDGE)
		return MDT_ERR_TOO_BIG;
	a->sum = md_calloc((size_t)a->gw * a->gh * 3, sizeof(uint16_t));
	a->cx = md_calloc(a->gw, 1);
	a->cy = md_calloc(a->gh, 1);
	if (!a->sum || !a->cx || !a->cy)
		return MDT_ERR_NOMEM;
	for (uint32_t i = 0; i < a->cw; i++)
		a->cx[(uint64_t)i * a->gw / a->cw]++;
	for (uint32_t i = 0; i < a->ch; i++)
		a->cy[(uint64_t)i * a->gh / a->ch]++;
	return MDT_OK;
}

static void acc_free(struct acc *a) {
	md_free(a->sum);
	md_free(a->cx);
	md_free(a->cy);
	a->sum = NULL;
	a->cx = a->cy = NULL;
}

static inline void acc_put(struct acc *a, uint32_t x, uint32_t y, const uint8_t *rgb) {
	if (x < a->ox || y < a->oy || x >= a->ox + a->cw || y >= a->oy + a->ch)
		return;
	uint32_t gx = (uint32_t)((uint64_t)(x - a->ox) * a->gw / a->cw);
	uint32_t gy = (uint32_t)((uint64_t)(y - a->oy) * a->gh / a->ch);
	uint16_t *p = a->sum + ((size_t)gy * a->gw + gx) * 3;
	p[0] = (uint16_t)(p[0] + rgb[0]);
	p[1] = (uint16_t)(p[1] + rgb[1]);
	p[2] = (uint16_t)(p[2] + rgb[2]);
}

/* Average colour of grid cell (x, y). */
static void acc_px(const struct acc *a, uint32_t x, uint32_t y, uint8_t rgb[3]) {
	const uint16_t *p = a->sum + ((size_t)y * a->gw + x) * 3;
	uint32_t n = (uint32_t)a->cx[x] * a->cy[y];

	for (int c = 0; c < 3; c++)
		rgb[c] = (uint8_t)((p[c] + n / 2) / n);
}

static uint16_t rgb565(const uint8_t *p) {
	return (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
}

/* Grid cells [*c0, *c1) of output column or row t of n: area average down, nearest up. */
static void span(uint32_t t, uint32_t n, uint32_t g, uint32_t *c0, uint32_t *c1) {
	*c0 = t * g / n;
	*c1 = (t + 1) * g / n;
	if (*c1 <= *c0)
		*c1 = *c0 + 1;
}

/* Scales the grid to tw x th RGB565, then turns it by quarter turns clockwise. */
static void emit(const struct acc *a, uint32_t tw, uint32_t th, unsigned turns, uint16_t *out) {
	uint8_t px[3];

	for (uint32_t ty = 0; ty < th; ty++) {
		uint32_t y0, y1;
		span(ty, th, a->gh, &y0, &y1);
		for (uint32_t tx = 0; tx < tw; tx++) {
			uint32_t x0, x1, s[3] = {0, 0, 0}, n = 0;
			span(tx, tw, a->gw, &x0, &x1);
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
			size_t at = turns == 1   ? (size_t)tx * th + (th - 1 - ty)
			            : turns == 2 ? (size_t)(th - 1 - ty) * tw + (tw - 1 - tx)
			            : turns == 3 ? (size_t)(tw - 1 - tx) * th + ty
			                         : (size_t)ty * tw + tx;
			out[at] = rgb565(px);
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

static void finish(const struct md_thumb_cfg *cfg, struct acc *a, uint16_t *out) {
	for (int i = 0; i < MDT_SIZES; i++) {
		emit(a, cfg->sizes[i], cfg->sizes[i], 0, out);
		out += (size_t)cfg->sizes[i] * cfg->sizes[i];
	}
}

/* JPEG: libjpeg-turbo (fw89_jpeg.h), at the smallest of its M/8 scales whose crop still covers
   the target, through mediad's counted allocator. */

struct jctx {
	struct jpeg_source_mgr pub;
	md_read_fn read;
	void *ctx;
	bool failed;
	uint8_t buf[1024];
};

/* One decode, on the heap: what the error path reads after the longjmp is never a local. */
struct jdec {
	struct jpeg_decompress_struct ci;
	struct fw89_jpeg_err e;
	struct jctx src;
	uint8_t *row;
};

static void j_init(j_decompress_ptr ci) {
	(void)ci;
}

static boolean j_fill(j_decompress_ptr ci) {
	struct jctx *j = (struct jctx *)ci->src;
	long r = j->read(j->ctx, j->buf, sizeof(j->buf));
	if (r < 0) {
		j->failed = true;
		fw89_jpeg_fail((j_common_ptr)ci, JERR_INPUT_EOF);
	}
	if (r == 0) {
		WARNMS(ci, JWRN_JPEG_EOF);
		j->buf[0] = 0xFF;
		j->buf[1] = JPEG_EOI;
		r = 2;
	}
	j->pub.next_input_byte = j->buf;
	j->pub.bytes_in_buffer = (size_t)r;
	return TRUE;
}

static void j_skip(j_decompress_ptr ci, long n) {
	struct jctx *j = (struct jctx *)ci->src;
	while (n > (long)j->pub.bytes_in_buffer) {
		n -= (long)j->pub.bytes_in_buffer;
		j_fill(ci);
	}
	if (n > 0) {
		j->pub.next_input_byte += n;
		j->pub.bytes_in_buffer -= (size_t)n;
	}
}

static void j_term(j_decompress_ptr ci) {
	(void)ci;
}

/* The crop of a w x h picture is at least tw x th. */
static bool covers(uint32_t w, uint32_t h, uint32_t tw, uint32_t th) {
	uint32_t cw, ch;
	crop(w, h, tw, th, &cw, &ch);
	return cw >= tw && ch >= th;
}

static int decode_jpeg(const struct md_thumb_cfg *cfg, uint32_t tw, uint32_t th, md_read_fn read,
        void *ctx, struct acc *a) {
	struct jdec *d = md_calloc(1, sizeof(*d));
	volatile int ret = MDT_OK;
	if (!d)
		return MDT_ERR_NOMEM;
	d->ci.err = fw89_jpeg_err(&d->e, JPEG_HEAP, PIC_RESERVE);
	d->e.alloc = md_alloc;
	d->e.free = md_free;
	if (fw89_jpeg_setjmp(&d->e)) {
		ret = d->src.failed                             ? MDT_ERR_IO
		      : d->e.low                                ? MDT_ERR_NOMEM
		      : d->e.over                               ? MDT_ERR_TOO_BIG
		      : d->e.pub.msg_code == JERR_OUT_OF_MEMORY ? MDT_ERR_NOMEM
		                                                : MDT_ERR_DECODE;
		goto out;
	}
	jpeg_create_decompress(&d->ci);
	d->src.read = read;
	d->src.ctx = ctx;
	d->src.pub.init_source = j_init;
	d->src.pub.fill_input_buffer = j_fill;
	d->src.pub.skip_input_data = j_skip;
	d->src.pub.resync_to_restart = jpeg_resync_to_restart;
	d->src.pub.term_source = j_term;
	d->ci.src = &d->src.pub;
	jpeg_read_header(&d->ci, TRUE);
	uint32_t w = d->ci.image_width, h = d->ci.image_height;
	unsigned m = 1;
	while (m < 8 && !covers((uint32_t)(((uint64_t)w * m + 7) / 8),
	                        (uint32_t)(((uint64_t)h * m + 7) / 8), tw, th))
		m++;
	d->ci.scale_num = m;
	d->ci.scale_denom = 8;
	d->ci.out_color_space = JCS_RGB;
	d->ci.do_fancy_upsampling = FALSE;
	if (d->ci.jpeg_color_space == JCS_CMYK || d->ci.jpeg_color_space == JCS_YCCK) {
		/* Left to mediad/picture.h, which converts it (mdi_fit_file); a cover has none. */
		ret = MDT_ERR_DECODE;
		goto out;
	}
	jpeg_calc_output_dimensions(&d->ci);
	w = d->ci.output_width;
	h = d->ci.output_height;
	if ((uint64_t)w * h > cfg->jpeg_max_pixels) {
		ret = MDT_ERR_TOO_BIG;
		goto out;
	}
	if ((ret = acc_init(a, w, h, tw, th)) != MDT_OK)
		goto out;
	if (!(d->row = md_alloc((size_t)w * 3))) {
		ret = MDT_ERR_NOMEM;
		goto out;
	}
	jpeg_start_decompress(&d->ci);
	while (d->ci.output_scanline < h) {
		JSAMPROW r = d->row;
		uint32_t y = d->ci.output_scanline;
		jpeg_read_scanlines(&d->ci, &r, 1);
		for (uint32_t x = 0; x < w; x++)
			acc_put(a, x, y, d->row + x * 3);
	}
out:
	jpeg_destroy_decompress(&d->ci);
	md_free(d->row);
	md_free(d);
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

static int decode_png(const struct md_thumb_cfg *cfg, uint32_t tw, uint32_t th, size_t size,
        md_read_fn read, void *ctx, struct acc *a) {
	uint8_t *in, *img = NULL;
	size_t len;
	unsigned w, h, err, bpp;
	LodePNGState st;
	int ret;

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
		return err == 83 ? MDT_ERR_NOMEM : MDT_ERR_DECODE; /* 83: lodepng's out of memory */
	}
	ret = acc_init(a, w, h, tw, th);
	if (ret == MDT_OK) {
		uint8_t bg[3] = {(uint8_t)(cfg->bg >> 16), (uint8_t)(cfg->bg >> 8), (uint8_t)cfg->bg};
		for (uint32_t y = 0; y < h; y++) {
			for (uint32_t x = 0; x < w; x++) {
				const uint8_t *p = img + ((size_t)y * w + x) * bpp;
				uint8_t rgb[3];
				uint32_t alpha = bpp == 4 ? p[3] : 255;
				for (int c = 0; c < 3; c++)
					rgb[c] = (uint8_t)((p[c] * alpha + bg[c] * (255 - alpha) + 127) / 255);
				acc_put(a, x, y, rgb);
			}
		}
	} else {
		acc_free(a);
	}
	lodepng_free(img);
	return ret;
}

static int decode(const struct md_thumb_cfg *cfg, int mime, uint32_t tw, uint32_t th, size_t size,
        md_read_fn read, void *ctx, struct acc *a) {
	memset(a, 0, sizeof(*a));
	if (mime == TAGS_MIME_JPEG)
		return decode_jpeg(cfg, tw, th, read, ctx, a);
	if (mime == TAGS_MIME_PNG)
		return decode_png(cfg, tw, th, size, read, ctx, a);
	return MDT_ERR_DECODE;
}

int md_thumb_decode(const struct md_thumb_cfg *cfg, int mime, size_t size, md_read_fn read,
        void *ctx, uint16_t *out) {
	struct acc a;
	uint16_t t = largest(cfg);
	int ret = decode(cfg, mime, t, t, size, read, ctx, &a);
	if (ret == MDT_OK)
		finish(cfg, &a, out);
	acc_free(&a);
	return ret;
}

/* Pictures (mediad/image.h) */

struct fd_src {
	int fd;
};

static long fd_read(void *ctx, void *buf, size_t n) {
	return (long)read(((struct fd_src *)ctx)->fd, buf, n);
}

static int pic_err(int err) {
	return err == -ENOENT   ? MDT_ERR_MISSING
	       : err == -EIO    ? MDT_ERR_IO
	       : err == -EFBIG  ? MDT_ERR_TOO_BIG
	       : err == -ENOMEM ? MDT_ERR_NOMEM
	                        : MDT_ERR_DECODE;
}

/* The pictures the decoders above don't take (other formats, progressive JPEGs, large PNGs),
   through mediad/picture.h: decoded to the size that covers w x h, then cropped as theirs. */
static int fit_picture(const char *path, uint16_t w, uint16_t h, uint32_t bg, struct acc *a) {
	struct pic_info info;
	struct pic *p;
	int ret = pic_probe_still(path, &info);
	memset(a, 0, sizeof(*a));
	if (ret)
		return pic_err(ret);
	struct pic_opts o = {.bg = bg, .flags = PIC_OPEN_STILL};
	if ((uint64_t)info.w * h > (uint64_t)info.h * w) {
		o.max_h = h;
		o.max_w = (uint32_t)((uint64_t)info.w * h / info.h) + 1;
	} else {
		o.max_w = w;
		o.max_h = (uint32_t)((uint64_t)info.h * w / info.w) + 1;
	}
	if ((ret = pic_open(path, &o, &p)) != 0)
		return pic_err(ret);
	ret = acc_init(a, p->w, p->h, w, h);
	for (uint32_t y = 0; ret == MDT_OK && y < p->h; y++)
		for (uint32_t x = 0; x < p->w; x++) {
			uint16_t c = p->px[(size_t)y * p->w + x];
			uint8_t r = c >> 11, g = c >> 5 & 63, b = c & 31;
			uint8_t rgb[3] = {(uint8_t)(r << 3 | r >> 2), (uint8_t)(g << 2 | g >> 4),
			        (uint8_t)(b << 3 | b >> 2)};
			acc_put(a, x, y, rgb);
		}
	pic_close(p);
	return ret;
}

int mdi_fit_file(const char *path, uint16_t w, uint16_t h, uint32_t bg, uint16_t *out) {
	struct md_thumb_cfg cfg = {
	        .bg = bg,
	        .png_max_pixels = MDI_PNG_MAX_PIXELS,
	        .jpeg_max_pixels = MDI_JPEG_MAX_PIXELS,
	        .max_input = MDI_MAX_INPUT,
	};
	struct fd_src src = {.fd = open(path, O_RDONLY)};
	uint8_t head[8];
	struct stat st;
	struct acc a;
	struct pic_info info;
	unsigned turns = 0;
	int mime, ret;

	if (w == 0 || h == 0)
		return MDT_ERR_DECODE;
	if (src.fd < 0)
		return MDT_ERR_MISSING;
	if (fstat(src.fd, &st) != 0 || read(src.fd, head, sizeof(head)) != (ssize_t)sizeof(head) ||
	        lseek(src.fd, 0, SEEK_SET) != 0) {
		close(src.fd);
		return MDT_ERR_IO;
	}
	mime = head[0] == 0xFF && head[1] == 0xD8          ? TAGS_MIME_JPEG
	       : memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0 ? TAGS_MIME_PNG
	                                                   : TAGS_MIME_OTHER;
	/* Fitted lying as the file has it, and turned upright as it is written out. */
	if (mime == TAGS_MIME_JPEG && pic_probe(path, &info) == 0)
		turns = info.turns & 3;
	uint16_t fw = turns & 1 ? h : w, fh = turns & 1 ? w : h;
	ret = decode(&cfg, mime, fw, fh, (size_t)st.st_size, fd_read, &src, &a);
	close(src.fd);
	if (ret == MDT_ERR_DECODE || ret == MDT_ERR_TOO_BIG || ret == MDT_ERR_NOMEM) {
		acc_free(&a);
		ret = fit_picture(path, fw, fh, bg, &a);
	}
	if (ret == MDT_OK)
		emit(&a, fw, fh, turns, out);
	acc_free(&a);
	return ret;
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
		return errno == ENOENT ? MDT_OK : MDT_ERR_IO;
	if (fstat(t->fd, &st) != 0 || (st.st_size >= (off_t)sizeof(h) &&
	        pread(t->fd, &h, sizeof(h), 0) != (ssize_t)sizeof(h))) {
		mdt_close(t);
		return MDT_ERR_IO;
	}
	if (st.st_size < (off_t)sizeof(h) || memcmp(h.magic, MDT_MAGIC, sizeof(MDT_MAGIC)) != 0 ||
	        h.version != MDT_VERSION) {
		mdt_close(t);
		return MDT_ERR_FORMAT;
	}
	memcpy(t->sizes, h.sizes, sizeof(t->sizes));
	t->file_size = (uint64_t)st.st_size;
	for (pos = sizeof(h); pos + sizeof(struct mdt_record) <= t->file_size;) {
		struct mdt_record r;
		if (pread(t->fd, &r, sizeof(r), (off_t)pos) != (ssize_t)sizeof(r)) {
			mdt_close(t);
			return MDT_ERR_IO;
		}
		if (r.magic != MDT_RECORD_MAGIC || r.key == 0 || r.mask >= (1u << MDT_SIZES))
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

static uint64_t valid_bytes(const struct mdt *t) {
	uint64_t end = sizeof(struct mdt_file_header);
	for (uint32_t i = 0; i < t->n; i++)
		end += sizeof(struct mdt_record) + record_pixels(t->sizes, t->e[i].mask) * 2;
	return end;
}

bool mdt_complete(const char *path) {
	struct mdt t;
	if (mdt_open(&t, path) != MDT_OK || t.fd < 0)
		return false;
	bool ok = valid_bytes(&t) == t.file_size;
	mdt_close(&t);
	return ok;
}

/* Called by the sole writer before a scan. A reader stops at the first torn
 * record, so appending after one would hide all the following covers. */
bool mdt_prepare_append(struct mdt *t, const char *path) {
	struct stat st;
	if (stat(path, &st) != 0) {
		if (errno != ENOENT)
			return false;
		mdt_close(t);
		return true;
	}
	if (t->fd < 0 || (uint64_t)st.st_size != t->file_size) {
		mdt_close(t);
		if (mdt_open(t, path) != MDT_OK || t->fd < 0)
			return false;
	}
	uint64_t end = valid_bytes(t);
	if (end == t->file_size)
		return true;
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return false;
	bool ok = ftruncate(fd, (off_t)end) == 0;
	if (close(fd) || !ok)
		return false;
	t->file_size = end;
	return true;
}
