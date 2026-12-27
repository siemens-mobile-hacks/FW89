/* SPDX-License-Identifier: MIT */
/* services/encode's JPEG and BMP writers on camera frames (siecamera's format 2 through
   siecamera_image_pair), for check_jpeg.py; enc_m4v_work's estimate of PacketVideo's heap. */
#define _GNU_SOURCE /* memmem */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <encode/encode.h>
#include "siecamera.h"

static uint8_t scene_y(unsigned x, unsigned y, unsigned w, unsigned h) {
	unsigned v = 30 + 180 * x / w;
	if ((x / 40 + y / 40) % 2)
		v = 255 - v;
	if (y > h * 3 / 4)
		v = 16 + 200 * y / h;
	return (uint8_t)v;
}
static uint8_t scene_cb(unsigned x, unsigned y, unsigned w, unsigned h) {
	(void)h;
	return (uint8_t)(64 + 128 * x / w + (y % 64 > 32 ? 8 : 0));
}
static uint8_t scene_cr(unsigned x, unsigned y, unsigned w, unsigned h) {
	(void)w;
	(void)x;
	return (uint8_t)(200 - 140 * y / h);
}

static void write_format2(uint8_t *out, unsigned w, unsigned h, bool cr_first) {
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *o = out + (size_t)p * 3 * w;
		for (unsigned x = 0; x < w; x++)
			o[x] = scene_y(x, 2 * p, w, h);
		o += w;
		for (unsigned x = 0; x < w; x += 16, o += 32) {
			for (unsigned i = 0; i < 16; i++)
				o[i] = scene_y(x + i, 2 * p + 1, w, h);
			for (unsigned i = 0; i < 8; i++) {
				uint8_t cb = scene_cb(x + 2 * i, 2 * p + 1, w, h);
				uint8_t cr = scene_cr(x + 2 * i, 2 * p + 1, w, h);
				o[16 + i] = cr_first ? cr : cb;
				o[24 + i] = cr_first ? cb : cr;
			}
		}
	}
}

struct pic {
	struct enc_picture p;
	const struct siecamera_image *im;
	uint8_t work[SIECAMERA_IMAGE_WORK(1280)];
};

static void pic_pair(void *ctx, unsigned p, uint8_t *y0, uint8_t *y1, uint8_t *cb, uint8_t *cr) {
	struct pic *c = ctx;
	siecamera_image_pair(c->im, p, y0, y1, cb, cr, c->work);
}

/* The returned struct points at itself through ctx: fixed up by the caller's copy. */
static struct pic picture(const struct siecamera_image *im) {
	struct pic c = {{im->width, im->height, pic_pair, NULL}, im, {0}};
	return c;
}

struct sink {
	FILE *f;
	int fail;
	size_t at;
	bool ended;
};

static int sink(void *ctx, const void *data, size_t n) {
	struct sink *s = ctx;
	/* encode.h's promise to the card: on a sector and a cache line, only the last piece short. */
	assert(n && !s->ended && s->at % ENC_SECTOR == 0 && (uintptr_t)data % ENC_ALIGN == 0);
	s->ended = n % ENC_SECTOR || n < ENC_PIECE;
	s->at += n;
	if (s->fail)
		return s->fail;
	return fwrite(data, 1, n, s->f) == n ? 0 : -EIO;
}

static void write_reference(const char *path, const struct siecamera_image *im) {
	FILE *f = fopen(path, "wb");
	assert(f);
	fprintf(f, "P6\n%u %u\n255\n", im->width, im->height);
	uint8_t *y0 = malloc(im->width), *y1 = malloc(im->width), *cb = malloc(im->width / 2),
	        *cr = malloc(im->width / 2), *bgr = malloc(3 * im->width),
	        *work = malloc(SIECAMERA_IMAGE_WORK(im->frame.width));
	for (unsigned p = 0; p < im->height / 2u; p++) {
		siecamera_image_pair(im, p, y0, y1, cb, cr, work);
		for (int r = 0; r < 2; r++) {
			siecamera_bgr_row(r ? y1 : y0, cb, cr, im->width, bgr);
			for (unsigned x = 0; x < im->width; x++) {
				uint8_t t = bgr[3 * x];
				bgr[3 * x] = bgr[3 * x + 2];
				bgr[3 * x + 2] = t;
			}
			fwrite(bgr, 3, im->width, f);
		}
	}
	free(y0), free(y1), free(cb), free(cr), free(bgr), free(work);
	fclose(f);
}

struct mem {
	uint8_t *data;
	size_t len, cap;
	unsigned writes;
};

static int mem_write(void *ctx, const void *data, size_t n) {
	struct mem *m = ctx;
	assert(n && m->len + n <= m->cap);
	memcpy(m->data + m->len, data, n);
	m->len += n;
	m->writes++;
	return 0;
}

static const struct enc_exif exif_example = {
        "Siemens", "EL71", "FW89 0.1.0-dev 0000000", 2026, 12, 19, 21, 7, 5, true, -360};

/* The segment's framing and what is left out; the fields themselves are checked by check_jpeg.py
   (Pillow, exiftool) on exif-*.jpg. */
static void test_exif(const char *dir) {
	uint8_t seg[ENC_EXIF_MAX];
	size_t n = enc_exif(&exif_example, 1280, 1024, seg, sizeof(seg));
	assert(n > 200 && n <= sizeof(seg) && seg[0] == 0xff && seg[1] == 0xe1);
	assert((size_t)(seg[2] << 8 | seg[3]) == n - 2 && !memcmp(seg + 4, "Exif\0\0II*\0", 10));
	assert(!enc_exif(&exif_example, 1280, 1024, seg, n - 1));
	assert(!enc_exif(&exif_example, 1280, 1024, seg, 10));
	struct enc_exif bare = {NULL, "", NULL, 0, 0, 0, 0, 0, 0, true, 60};
	size_t m = enc_exif(&bare, 2, 2, seg, sizeof(seg));
	assert(m && m < n && !memmem(seg, m, "0000:", 5) && !memmem(seg, m, "+01:00", 6));
	char longest[41];
	memset(longest, 'x', 40);
	longest[40] = '\0';
	struct enc_exif big = exif_example;
	big.make = big.model = big.software = longest;
	assert(enc_exif(&big, 1280, 1024, seg, ENC_EXIF_MAX));
	char huge[300];
	memset(huge, 'x', sizeof(huge) - 1);
	huge[sizeof(huge) - 1] = '\0';
	big.make = big.model = huge;

	uint8_t *buf = malloc(320 * 240 * 3 / 2);
	write_format2(buf, 320, 240, false);
	struct siecamera_image im = {{buf, 320, 240, false}, false, 0, 0, 320, 240};
	struct pic pic = picture(&im);
	pic.p.ctx = &pic;
	void *work = malloc(enc_jpeg_work(&pic.p));
	struct mem plain = {malloc(1 << 20), 0, 1 << 20, 0}, with = {malloc(1 << 20), 0, 1 << 20, 0};
	assert(!enc_jpeg(&pic.p, 90, mem_write, &plain, work));
	assert(!enc_jpeg_exif(&pic.p, 90, &exif_example, mem_write, &with, work));
	assert(enc_jpeg_exif(&pic.p, 90, &big, mem_write, &with, work) == -EINVAL);
	n = enc_exif(&exif_example, 320, 240, seg, sizeof(seg));
	/* SOI, APP1, then the same stream as without it. */
	assert(with.len == plain.len + n && !memcmp(with.data + 2, seg, n));
	assert(!memcmp(with.data + 2 + n, plain.data + 2, plain.len - 2));
	char path[512];
	snprintf(path, sizeof(path), "%s/exif-320x240.jpg", dir);
	FILE *f = fopen(path, "wb");
	assert(f && fwrite(with.data, 1, with.len, f) == with.len);
	fclose(f);
	snprintf(path, sizeof(path), "%s/exif-320x240.ppm", dir);
	write_reference(path, &im);

	/* Around a chip's data: the same segments but for the divisors, and luma's tables for all. */
	size_t head = plain.len;
	for (size_t i = 0; i + 14 < plain.len; i++)
		if (plain.data[i] == 0xff && plain.data[i + 1] == 0xda) {
			head = i + 14;
			break;
		}
	uint8_t data[3000], reciprocals[128];
	for (size_t i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 7);
	struct mem wrapped = {malloc(1 << 20), 0, 1 << 20, 0};
	assert(!enc_jpeg_wrap(320, 240, 90, NULL, data, sizeof(data), mem_write, &wrapped, work));
	assert(wrapped.len == head + sizeof(data));
	assert(!memcmp(wrapped.data + head, data, sizeof(data)));
	const uint8_t *sos = wrapped.data + head - 14;
	assert(sos[0] == 0xff && sos[1] == 0xda && !sos[6] && !sos[8] && !sos[10]);
	enc_jpeg_reciprocals(90, reciprocals);
	for (unsigned t = 0; t < 2; t++)
		for (unsigned i = 0; i < 64; i++) {
			unsigned q = plain.data[25 + t * 65 + i], chip = wrapped.data[25 + t * 65 + i];
			unsigned r = reciprocals[t * 64 + i];
			assert(r && chip * r >= 256 - r && chip * r <= 256 + r);
			assert(chip * 10 >= q * 8 && chip * 10 <= q * 13);
		}

	/* A chip's whole file: its bytes but SOI and what follows EOI, behind the Exif, which has the
	   frame header's size. */
	struct enc_exif exif = {.make = "Siemens", .model = "CX65", .year = 2026, .month = 1, .day = 2};
	uint8_t segment[ENC_EXIF_MAX];
	struct mem tagged = {malloc(1 << 20), 0, 1 << 20, 0}, padded = {malloc(1 << 20), 0, 1 << 20, 0};
	memcpy(padded.data, plain.data, plain.len);
	memset(padded.data + plain.len, 0, 9);
	assert(!enc_jpeg_tag(&exif, padded.data, plain.len + 9, mem_write, &tagged, work));
	size_t app1 = enc_exif(&exif, 320, 240, segment, sizeof(segment));
	assert(app1 && tagged.len == plain.len + app1);
	assert(!memcmp(tagged.data, plain.data, 2) && !memcmp(tagged.data + 2, segment, app1));
	assert(!memcmp(tagged.data + 2 + app1, plain.data + 2, plain.len - 2));
	assert(enc_jpeg_tag(&exif, padded.data, 200, mem_write, &tagged, work) == -EBADMSG);
	assert(enc_jpeg_tag(&exif, padded.data + 1, plain.len, mem_write, &tagged, work) == -EBADMSG);
	free(tagged.data), free(padded.data);
	free(plain.data), free(with.data), free(wrapped.data), free(work), free(buf);
}

static void test_jpeg(const char *dir) {
	static const struct {
		const char *name;
		unsigned fw, fh;
		bool half;
		unsigned x, y, w, h, quality;
	} sizes[] = {{"1280x1024", 1280, 1024, false, 0, 0, 1280, 1024, 90},
	        {"640x480", 1280, 960, true, 0, 0, 640, 480, 90},
	        {"320x240", 320, 240, false, 0, 0, 320, 240, 90},
	        {"240x320", 1280, 960, true, 200, 80, 240, 320, 90},
	        {"320x240-q50", 320, 240, false, 0, 0, 320, 240, 50},
	        {"100x58-q100", 320, 240, false, 10, 20, 100, 58, 100}};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		uint8_t *buf = malloc(sizes[i].fw * sizes[i].fh * 3 / 2);
		write_format2(buf, sizes[i].fw, sizes[i].fh, false);
		struct siecamera_image im = {{buf, (uint16_t)sizes[i].fw, (uint16_t)sizes[i].fh, false},
		        sizes[i].half, (uint16_t)sizes[i].x, (uint16_t)sizes[i].y, (uint16_t)sizes[i].w,
		        (uint16_t)sizes[i].h};
		struct pic pic = picture(&im);
		pic.p.ctx = &pic;
		void *work = malloc(enc_jpeg_work(&pic.p));
		char path[512];
		snprintf(path, sizeof(path), "%s/%s.jpg", dir, sizes[i].name);
		struct sink s = {.f = fopen(path, "wb")};
		assert(s.f);
		assert(!enc_jpeg(&pic.p, sizes[i].quality, sink, &s, work));
		fclose(s.f);
		snprintf(path, sizeof(path), "%s/%s.ppm", dir, sizes[i].name);
		write_reference(path, &im);
		if (!i) {
			s = (struct sink){.fail = -ENOSPC};
			assert(enc_jpeg(&pic.p, 90, sink, &s, work) == -ENOSPC);
		}
		free(work);
		free(buf);
	}
}

static uint32_t get32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint8_t clamp(double v) {
	return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)(v + 0.5);
}

/* Every still size and an odd stride: the header, the length, the rows bottom-up against the
   decoder's own rows and, unscaled, against full-range BT.601 of the scene itself. The files go
   to dir for check_jpeg.py, which decodes them with Pillow. */
static void test_bmp(const char *dir) {
	static const struct {
		const char *name;
		unsigned fw, fh;
		bool half;
		unsigned x, y, w, h;
	} sizes[] = {{"1280x1024", 1280, 1024, false, 0, 0, 1280, 1024},
	        {"640x480", 1280, 960, true, 0, 0, 640, 480},
	        {"320x240", 320, 240, false, 0, 0, 320, 240},
	        {"240x320", 1280, 960, true, 200, 80, 240, 320},
	        {"102x58", 320, 240, false, 10, 20, 102, 58}};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned w = sizes[i].w, h = sizes[i].h, stride = (3 * w + 3) & ~3u;
		uint8_t *buf = malloc(sizes[i].fw * sizes[i].fh * 3 / 2);
		write_format2(buf, sizes[i].fw, sizes[i].fh, i == 2);
		struct siecamera_image im = {{buf, (uint16_t)sizes[i].fw, (uint16_t)sizes[i].fh, i == 2},
		        sizes[i].half, (uint16_t)sizes[i].x, (uint16_t)sizes[i].y, (uint16_t)w,
		        (uint16_t)h};
		struct pic pic = picture(&im);
		pic.p.ctx = &pic;
		size_t work_size = enc_bmp_work(&pic.p);
		if (i == 0)
			assert(work_size > 3 * 1280 + ENC_PIECE && work_size < 16 * 1024);
		void *work = malloc(work_size);
		struct mem m = {malloc(enc_bmp_size(&pic.p)), 0, enc_bmp_size(&pic.p), 0};
		assert(!enc_bmp(&pic.p, mem_write, &m, work));
		const uint8_t *f = m.data;
		assert(m.len == 54 + (size_t)stride * h && m.writes <= m.len / ENC_PIECE + 1);
		assert(f[0] == 'B' && f[1] == 'M' && get32(f + 2) == m.len && get32(f + 10) == 54);
		assert(get32(f + 14) == 40 && get32(f + 18) == w && get32(f + 22) == h);
		assert(f[26] == 1 && f[27] == 0 && f[28] == 24 && f[29] == 0 && get32(f + 30) == 0);
		assert(get32(f + 34) == stride * h);

		uint8_t *y0 = malloc(w), *y1 = malloc(w), *cb = malloc(w / 2), *cr = malloc(w / 2),
		        *bgr = malloc(3 * w), *scratch = malloc(SIECAMERA_IMAGE_WORK(im.frame.width));
		const unsigned rows[] = {0, 1, h / 2 - 1, h / 2, h - 2, h - 1};
		for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
			unsigned y = rows[r];
			siecamera_image_pair(&im, y / 2, y0, y1, cb, cr, scratch);
			siecamera_bgr_row(y % 2 ? y1 : y0, cb, cr, w, bgr);
			const uint8_t *line = f + 54 + (size_t)(h - 1 - y) * stride;
			assert(!memcmp(line, bgr, 3 * w));
			for (unsigned x = 3 * w; x < stride; x++)
				assert(!line[x]);
			if (sizes[i].half)
				continue;
			for (unsigned x = 0; x < w; x += w / 4 - 1) {
				unsigned sx = x + sizes[i].x, sy = y + sizes[i].y, fw = sizes[i].fw;
				unsigned fh = sizes[i].fh, cx = sx & ~1u, cy = sy | 1u;
				double Y = scene_y(sx, sy, fw, fh), U = scene_cb(cx, cy, fw, fh) - 128.0,
				       V = scene_cr(cx, cy, fw, fh) - 128.0;
				uint8_t want[3] = {clamp(Y + 1.772 * U), clamp(Y - 0.344136 * U - 0.714136 * V),
				        clamp(Y + 1.402 * V)};
				for (int c = 0; c < 3; c++)
					assert(abs(line[3 * x + c] - want[c]) <= 1);
			}
		}
		free(y0), free(y1), free(cb), free(cr), free(bgr), free(scratch);

		char path[512];
		snprintf(path, sizeof(path), "%s/%s.bmp", dir, sizes[i].name);
		FILE *out = fopen(path, "wb");
		assert(out && fwrite(m.data, 1, m.len, out) == m.len);
		fclose(out);
		snprintf(path, sizeof(path), "%s/%s-bmp.ppm", dir, sizes[i].name);
		write_reference(path, &im);
		if (!i) {
			struct sink s = {.fail = -ENOSPC};
			assert(enc_bmp(&pic.p, sink, &s, work) == -ENOSPC);
			pic.p.width = 101;
			assert(enc_bmp(&pic.p, sink, &s, work) == -EINVAL);
		}
		free(m.data);
		free(work);
		free(buf);
	}
}

/* enc_m4v_work must cover what PacketVideo allocates at any size (host pointers are wider than
   the phone's, so the phone needs less). */
static void test_m4v_sizes(void) {
	static const unsigned sizes[][2] = {
	        {16, 16}, {128, 96}, {176, 144}, {320, 240}, {352, 288}, {1024, 64}};
	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		void *work = malloc(enc_m4v_work(sizes[i][0], sizes[i][1]));
		assert(work && !enc_m4v_init(work, NULL, 0, sizes[i][0], sizes[i][1]));
		free(work);
	}
	void *work = malloc(enc_m4v_work(176, 144));
	assert(work && enc_m4v_init(work, NULL, 0, 176, 140) == -EINVAL);
	assert(enc_m4v_init(work, NULL, 0, 368, 288) == -EINVAL); /* more than CIF's 396 macroblocks */
	free(work);
}

int main(int argc, char **argv) {
	assert(argc > 1);
	test_m4v_sizes();
	test_jpeg(argv[1]);
	test_exif(argv[1]);
	test_bmp(argv[1]);
	printf("encode tests passed\n");
	return 0;
}
