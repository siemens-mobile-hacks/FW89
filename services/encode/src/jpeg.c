/* SPDX-License-Identifier: MIT */
/*
 * A baseline JPEG encoder: JFIF (with an Exif segment if asked, exif.c), 4:2:0, the example tables
 * of ITU-T T.81 Annex K scaled by the IJG quality formula, a fixed-point AAN forward DCT whose
 * output scale is folded into the quantizer, and 16-row strips read from the picture source.
 */
#include <errno.h>
#include <string.h>
#include <encode/encode.h>
#include "dct.h"
#include "stage.h"

static const uint8_t zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19,
        26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29,
        22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static const uint8_t base_q[2][64] = {
        {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69,
                56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55,
                64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100,
                103, 99},
        {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99,
                99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};

static const uint8_t dc_bits[2][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
        {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0}};
static const uint8_t dc_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_bits[2][16] = {{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d},
        {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
static const uint8_t ac_vals[2][162] = {
        {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61,
                0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15,
                0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19,
                0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
                0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
                0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76,
                0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93,
                0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
                0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
                0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
                0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3,
                0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa},
        {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61,
                0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23,
                0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1,
                0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
                0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57,
                0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
                0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a,
                0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
                0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2,
                0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
                0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3,
                0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa}};

struct huff {
	uint16_t code[256];
	uint8_t size[256];
};

/* A coefficient, in zigzag order: |coef| below least is 0, else |coef| * recip >> 18, rounded. */
struct quant {
	uint32_t recip;
	uint16_t least;
	uint8_t at; /* natural order */
};

/* What a block can add: 64 codes of at most 27 bits, every byte an FF with its 00. */
#define BLOCK_MAX 440u

struct state {
	uint32_t acc;
	unsigned room; /* free bits in acc, its low end */
	int dc[3];
	uint8_t q[2][64]; /* zigzag order, as written to DQT */
	struct quant quant[2][64];
	struct huff dc_huff[2], ac_huff[2];
	int32_t block[64];
	struct stage out;
};

_Static_assert(
        ENC_EXIF_MAX + 700 + BLOCK_MAX < sizeof(((struct stage *)0)->stage), "headers, block");

static void put(struct state *s, uint8_t b) {
	s->out.stage[s->out.used++] = b;
}

static void put16(struct state *s, unsigned v) {
	put(s, (uint8_t)(v >> 8));
	put(s, (uint8_t)v);
}

/* The entropy-coded bits on their way out, in registers while a block is coded. */
struct bits {
	uint32_t acc;
	unsigned room;
	uint8_t *out;
};

static inline void bits(struct bits *b, uint32_t code, unsigned n) {
	if (n <= b->room) {
		b->room -= n;
		b->acc |= code << b->room;
		if (b->room)
			return;
		n = 0;
	} else {
		n -= b->room;
		b->acc |= code >> n;
	}
	uint32_t a = b->acc;
	uint8_t *o = b->out;
	if (a & ~(a + 0x01010101u) & 0x80808080u) {
		for (int shift = 24; shift >= 0; shift -= 8) {
			*o++ = (uint8_t)(a >> shift);
			if (o[-1] == 0xff)
				*o++ = 0;
		}
	} else {
		o[0] = (uint8_t)(a >> 24);
		o[1] = (uint8_t)(a >> 16);
		o[2] = (uint8_t)(a >> 8);
		o[3] = (uint8_t)a;
		o += 4;
	}
	b->out = o;
	b->room = 32 - n;
	b->acc = n ? code << b->room : 0;
}

/* The last bits, filled up with ones. */
static void finish(struct state *s) {
	unsigned n = 32 - s->room;
	uint32_t a = s->acc | (s->room == 32 ? 0xffffffffu : (1u << s->room) - 1);
	for (unsigned i = 0; i < (n + 7) / 8; i++) {
		put(s, (uint8_t)(a >> (24 - 8 * i)));
		if (s->out.stage[s->out.used - 1] == 0xff)
			put(s, 0);
	}
}

static void build(struct huff *h, const uint8_t *count, const uint8_t *vals) {
	unsigned code = 0, k = 0;
	for (unsigned len = 1; len <= 16; len++, code <<= 1)
		for (unsigned i = 0; i < count[len - 1]; i++, k++, code++) {
			h->code[vals[k]] = (uint16_t)code;
			h->size[vals[k]] = (uint8_t)len;
		}
}

static void divisors(unsigned quality, uint8_t out[2][64]) {
	if (quality < 1)
		quality = 1;
	if (quality > 100)
		quality = 100;
	unsigned scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	for (int t = 0; t < 2; t++)
		for (int i = 0; i < 64; i++) {
			unsigned q = (base_q[t][i] * scale + 50) / 100;
			out[t][i] = (uint8_t)(q < 1 ? 1 : q > 255 ? 255 : q);
		}
}

static void tables(struct state *s, unsigned quality) {
	divisors(quality, s->q);
	for (int t = 0; t < 2; t++)
		for (int i = 0; i < 64; i++) {
			unsigned q = s->q[t][i];
			/* Coefficient i (natural order) comes out of the DCT scaled by
			   aan[u] aan[v] / 2^28 * 8 * 4; quantized = coef * recip >> 18. */
			unsigned n = zigzag[i];
			uint64_t d = (uint64_t)q * enc_aan[n >> 3] * enc_aan[n & 7];
			uint32_t recip = (uint32_t)(((1ull << 41) + d / 2) / d);
			s->quant[t][i] =
			        (struct quant){recip, (uint16_t)(((1u << 17) + recip - 1) / recip), (uint8_t)n};
		}
	build(&s->dc_huff[0], dc_bits[0], dc_vals);
	build(&s->dc_huff[1], dc_bits[1], dc_vals);
	build(&s->ac_huff[0], ac_bits[0], ac_vals[0]);
	build(&s->ac_huff[1], ac_bits[1], ac_vals[1]);
}

/* A code and v's magnitude bits after it. */
static inline void emit(struct bits *b, const struct huff *h, unsigned run, int v) {
	unsigned n = v ? 32u - (unsigned)__builtin_clz((unsigned)(v < 0 ? -v : v)) : 0;
	unsigned symbol = run << 4 | n;
	uint32_t low = (uint32_t)(v + (v >> 31)) & ((1u << n) - 1);
	bits(b, (uint32_t)h->code[symbol] << n | low, h->size[symbol] + n);
}

static inline int quantized(const struct quant *q, int32_t v) {
	uint32_t n = (uint32_t)(((uint64_t)(uint32_t)(v < 0 ? -v : v) * q->recip + (1u << 17)) >> 18);
	return v < 0 ? -(int)n : (int)n;
}

/* An 8x8 block at p (stride) of component c. */
static void block(struct state *s, const uint8_t *p, unsigned stride, int c) {
	int t = c ? 1 : 0;
	int32_t *d = s->block;
	fetch(d, sizeof(s->block));
	enc_fdct(p, stride, d);
	fetch(s->out.stage + s->out.used, 64);
	const struct quant *q = s->quant[t], *end = q + 64;
	const struct huff *h = &s->ac_huff[t];
	struct bits b = {s->acc, s->room, s->out.stage + s->out.used};
	int dc = quantized(q, d[0]);
	emit(&b, &s->dc_huff[t], 0, dc - s->dc[c]);
	s->dc[c] = dc;
	unsigned run = 0;
	while (++q < end) {
		int32_t v = d[q->at], least = q->least;
		if (v < least && v > -least) {
			run++;
			continue;
		}
		for (; run >= 16; run -= 16)
			bits(&b, h->code[0xf0], h->size[0xf0]);
		emit(&b, h, run, quantized(q, v));
		run = 0;
	}
	if (run)
		bits(&b, h->code[0], h->size[0]);
	s->acc = b.acc;
	s->room = b.room;
	s->out.used = (unsigned)(b.out - s->out.stage);
	stage_drain(&s->out);
}

/* SOI, the Exif APP1 (the stage holds it, after SOI), then JFIF's APP0: Exif readers find their
   segment first, and JFIF readers find APP0 among the application segments. */
static void headers(struct state *s, unsigned w, unsigned h, size_t exif, bool luma_only) {
	static const uint8_t jfif[] = {
	        0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
	s->out.stage[0] = 0xff;
	s->out.stage[1] = 0xd8;
	s->out.used = 2 + (unsigned)exif;
	for (size_t i = 0; i < sizeof(jfif); i++)
		put(s, jfif[i]);
	put16(s, 0xffdb);
	put16(s, 2 + 2 * 65);
	for (int t = 0; t < 2; t++) {
		put(s, (uint8_t)t);
		for (int i = 0; i < 64; i++)
			put(s, s->q[t][i]);
	}
	static const uint8_t sof[] = {3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
	put16(s, 0xffc0);
	put16(s, 17);
	put(s, 8);
	put16(s, h);
	put16(s, w);
	for (size_t i = 0; i < sizeof(sof); i++)
		put(s, sof[i]);
	put16(s, 0xffc4);
	put16(s, 2 + 2 * (17 + 12) + 2 * (17 + 162));
	for (int t = 0; t < 2; t++) {
		put(s, (uint8_t)t);
		for (int i = 0; i < 16; i++)
			put(s, dc_bits[t][i]);
		for (int i = 0; i < 12; i++)
			put(s, dc_vals[i]);
		put(s, (uint8_t)(0x10 | t));
		for (int i = 0; i < 16; i++)
			put(s, ac_bits[t][i]);
		for (int i = 0; i < 162; i++)
			put(s, ac_vals[t][i]);
	}
	static const uint8_t sos[] = {0xff, 0xda, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0};
	for (size_t i = 0; i < sizeof(sos); i++)
		put(s, luma_only && sos[i] == 0x11 ? 0 : sos[i]);
}

static unsigned padded(unsigned n) {
	return (n + 15) & ~15u;
}

size_t enc_jpeg_work(const struct enc_picture *im) {
	return sizeof(struct state) + 24u * padded(im->width) + ENC_ALIGN;
}

int enc_jpeg(
        const struct enc_picture *im, unsigned quality, enc_write_fn write, void *ctx, void *work) {
	return enc_jpeg_exif(im, quality, NULL, write, ctx, work);
}

int enc_jpeg_exif(const struct enc_picture *im, unsigned quality, const struct enc_exif *exif,
        enc_write_fn write, void *ctx, void *work) {
	if (!im->width || !im->height || im->width % 2 || im->height % 2)
		return -EINVAL;
	struct state *s =
	        (struct state *)(((uintptr_t)work + ENC_ALIGN - 1) & ~(uintptr_t)(ENC_ALIGN - 1));
	memset(s, 0, sizeof(*s));
	size_t app1 = exif ? enc_exif(exif, im->width, im->height, s->out.stage + 2, ENC_EXIF_MAX) : 0;
	if (exif && !app1)
		return -EINVAL;
	s->out.write = write;
	s->out.ctx = ctx;
	s->room = 32;
	tables(s, quality);
	unsigned w = im->width, h = im->height, pw = padded(w);
	uint8_t *ys = (uint8_t *)(s + 1), *cbs = ys + 16 * pw, *crs = cbs + 8 * (pw / 2);
	headers(s, w, h, app1, false);
	stage_drain(&s->out);
	for (unsigned top = 0; top < h; top += 16) {
		for (unsigned k = 0; k < 8; k++) {
			uint8_t *y0 = ys + 2 * k * pw, *y1 = y0 + pw;
			uint8_t *cb = cbs + k * (pw / 2), *cr = crs + k * (pw / 2);
			if (top + 2 * k < h) {
				im->pair(im->ctx, top / 2 + k, y0, y1, cb, cr);
				for (unsigned x = w; x < pw; x++) {
					y0[x] = y0[w - 1];
					y1[x] = y1[w - 1];
				}
				for (unsigned x = w / 2; x < pw / 2; x++) {
					cb[x] = cb[w / 2 - 1];
					cr[x] = cr[w / 2 - 1];
				}
			} else {
				memcpy(y0, y0 - pw, pw);
				memcpy(y1, y0 - pw, pw);
				memcpy(cb, cb - pw / 2, pw / 2);
				memcpy(cr, cr - pw / 2, pw / 2);
			}
		}
		for (unsigned x = 0; x < pw; x += 16) {
			block(s, ys + x, pw, 0);
			block(s, ys + x + 8, pw, 0);
			block(s, ys + 8 * pw + x, pw, 0);
			block(s, ys + 8 * pw + x + 8, pw, 0);
			block(s, cbs + x / 2, pw / 2, 1);
			block(s, crs + x / 2, pw / 2, 2);
		}
		if (s->out.error)
			return s->out.error;
	}
	finish(s);
	put16(s, 0xffd9);
	return stage_end(&s->out);
}

static unsigned reciprocal(unsigned q) {
	unsigned r = (256 + q / 2) / q;
	return r > 255 ? 255 : r;
}

void enc_jpeg_reciprocals(unsigned quality, uint8_t reciprocals[128]) {
	uint8_t q[2][64];
	divisors(quality, q);
	for (int i = 0; i < 128; i++)
		reciprocals[i] = (uint8_t)reciprocal(q[i / 64][i % 64]);
}

size_t enc_jpeg_wrap_work(void) {
	return sizeof(struct state) + ENC_ALIGN;
}

static void copy_through(struct state *s, const uint8_t *data, size_t n) {
	stage_drain(&s->out);
	for (size_t k; n && !s->out.error; data += k, n -= k) {
		k = n < STAGE ? n : STAGE;
		memcpy(s->out.stage + s->out.used, data, k);
		s->out.used += (unsigned)k;
		stage_drain(&s->out);
	}
}

/* The size in the frame header, which comes before the scan. */
static bool frame_size(const uint8_t *data, size_t n, unsigned *width, unsigned *height) {
	for (size_t at = 2; at + 9 <= n && data[at] == 0xff && data[at + 1] != 0xda;) {
		if (data[at + 1] >= 0xc0 && data[at + 1] <= 0xc2) {
			*height = (unsigned)data[at + 5] << 8 | data[at + 6];
			*width = (unsigned)data[at + 7] << 8 | data[at + 8];
			return *width && *height;
		}
		at += 2 + ((size_t)data[at + 2] << 8 | data[at + 3]);
	}
	return false;
}

int enc_jpeg_tag(const struct enc_exif *exif, const uint8_t *data, size_t n, enc_write_fn write,
        void *ctx, void *work) {
	unsigned width, height;
	struct state *s =
	        (struct state *)(((uintptr_t)work + ENC_ALIGN - 1) & ~(uintptr_t)(ENC_ALIGN - 1));
	while (n > 4 && !(data[n - 2] == 0xff && data[n - 1] == 0xd9))
		n--;
	if (n <= 4 || data[0] != 0xff || data[1] != 0xd8 || !frame_size(data, n, &width, &height))
		return -EBADMSG;
	memset(s, 0, sizeof(*s));
	size_t app1 = exif ? enc_exif(exif, width, height, s->out.stage + 2, ENC_EXIF_MAX) : 0;
	if (exif && !app1)
		return -EINVAL;
	s->out.write = write;
	s->out.ctx = ctx;
	s->out.stage[0] = 0xff;
	s->out.stage[1] = 0xd8;
	s->out.used = 2 + (unsigned)app1;
	copy_through(s, data + 2, n - 2);
	return s->out.error ? s->out.error : stage_end(&s->out);
}

int enc_jpeg_wrap(unsigned width, unsigned height, unsigned quality, const struct enc_exif *exif,
        const uint8_t *data, size_t n, enc_write_fn write, void *ctx, void *work) {
	struct state *s =
	        (struct state *)(((uintptr_t)work + ENC_ALIGN - 1) & ~(uintptr_t)(ENC_ALIGN - 1));
	memset(s, 0, sizeof(*s));
	size_t app1 = exif ? enc_exif(exif, width, height, s->out.stage + 2, ENC_EXIF_MAX) : 0;
	if (exif && !app1)
		return -EINVAL;
	s->out.write = write;
	s->out.ctx = ctx;
	divisors(quality, s->q);
	/* What the chip really divides by, which few bits of the reciprocal make differ: this is its
	   own inverse. */
	for (int t = 0; t < 2; t++)
		for (int i = 0; i < 64; i++)
			s->q[t][i] = (uint8_t)reciprocal(reciprocal(s->q[t][i]));
	headers(s, width, height, app1, true);
	copy_through(s, data, n);
	return s->out.error ? s->out.error : stage_end(&s->out);
}
