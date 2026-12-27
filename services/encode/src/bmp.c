/* SPDX-License-Identifier: MIT */
/* 24-bit BMPs, bottom-up, in row pairs as the picture source hands them out. */
#include <errno.h>
#include <string.h>
#include <encode/encode.h>
#include "stage.h"

static size_t stride(const struct enc_picture *im) {
	return (3u * im->width + 3u) & ~(size_t)3;
}

static inline uint8_t clamp(int v) {
	return (uint8_t)((unsigned)v <= 255 ? v : v < 0 ? 0 : 255);
}

#define CHUNK 64u /* pixels between two looks at the stage */

/* Full-range BT.601, as JFIF. */
static void bgr_row(
        const uint8_t *y, const uint8_t *cb, const uint8_t *cr, unsigned width, struct stage *out) {
	while (width) {
		unsigned n = width < CHUNK ? width : CHUNK;
		uint8_t *to = out->stage + out->used;
		fetch(to, 3 * n);
		for (const uint8_t *end = y + n; y < end; y += 2, to += 6) {
			int u = *cb++ - 128, v = *cr++ - 128;
			int b = (454 * u + 128) >> 8, g = (128 - 88 * u - 183 * v) >> 8;
			int r = (359 * v + 128) >> 8;
			to[0] = clamp(y[0] + b);
			to[1] = clamp(y[0] + g);
			to[2] = clamp(y[0] + r);
			to[3] = clamp(y[1] + b);
			to[4] = clamp(y[1] + g);
			to[5] = clamp(y[1] + r);
		}
		out->used += 3 * n;
		width -= n;
		stage_drain(out);
	}
}

static void le32(uint8_t *p, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

size_t enc_bmp_work(const struct enc_picture *im) {
	return ENC_ALIGN + sizeof(struct stage) + 3u * im->width;
}

size_t enc_bmp_size(const struct enc_picture *im) {
	return ENC_BMP_HEADER + stride(im) * im->height;
}

int enc_bmp(const struct enc_picture *im, enc_write_fn write, void *ctx, void *work) {
	if (!im->width || !im->height || im->width % 2 || im->height % 2)
		return -EINVAL;
	unsigned w = im->width;
	size_t row = stride(im);
	struct stage *out =
	        (struct stage *)(((uintptr_t)work + ENC_ALIGN - 1) & ~(uintptr_t)(ENC_ALIGN - 1));
	memset(out, 0, offsetof(struct stage, stage) + ENC_BMP_HEADER);
	out->write = write;
	out->ctx = ctx;
	uint8_t *h = out->stage;
	h[0] = 'B';
	h[1] = 'M';
	le32(h + 2, (uint32_t)enc_bmp_size(im));
	le32(h + 10, ENC_BMP_HEADER);
	le32(h + 14, 40);
	le32(h + 18, w);
	le32(h + 22, im->height);
	h[26] = 1;
	h[28] = 24;
	le32(h + 34, (uint32_t)(row * im->height));
	out->used = ENC_BMP_HEADER;
	uint8_t *y0 = (uint8_t *)(out + 1), *y1 = y0 + w, *cb = y1 + w, *cr = cb + w / 2;
	for (unsigned p = im->height / 2u; !out->error && p-- > 0;) {
		im->pair(im->ctx, p, y0, y1, cb, cr);
		for (unsigned r = 0; r < 2; r++) {
			bgr_row(r ? y0 : y1, cb, cr, w, out);
			for (size_t pad = 3 * w; pad < row; pad++)
				out->stage[out->used++] = 0;
		}
	}
	return stage_end(out);
}
