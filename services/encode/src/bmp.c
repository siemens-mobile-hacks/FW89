/* SPDX-License-Identifier: MIT */
/* 24-bit BMPs, bottom-up, written two rows at a time as the picture source hands them out. */
#include <errno.h>
#include <string.h>
#include <encode/encode.h>

static size_t stride(const struct enc_picture *im) {
	return (3u * im->width + 3u) & ~(size_t)3;
}

static uint8_t clamp(int v) {
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* Full-range BT.601, as JFIF. */
static void bgr_row(const uint8_t *y, const uint8_t *cb, const uint8_t *cr, unsigned width,
        uint8_t *bgr) {
	for (unsigned x = 0; x < width; x++) {
		int u = cb[x / 2] - 128, v = cr[x / 2] - 128, l = y[x] * 256 + 128;
		*bgr++ = clamp((l + 454 * u) >> 8);
		*bgr++ = clamp((l - 88 * u - 183 * v) >> 8);
		*bgr++ = clamp((l + 359 * v) >> 8);
	}
}

static void le32(uint8_t *p, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

size_t enc_bmp_work(const struct enc_picture *im) {
	return 3u * im->width + 2 * stride(im);
}

size_t enc_bmp_size(const struct enc_picture *im) {
	return ENC_BMP_HEADER + stride(im) * im->height;
}

int enc_bmp(
        const struct enc_picture *im, enc_write_fn write, void *ctx, void *work) {
	if (!im->width || !im->height || im->width % 2 || im->height % 2)
		return -EINVAL;
	unsigned w = im->width;
	size_t row = stride(im);
	uint8_t header[ENC_BMP_HEADER] = {'B', 'M'};
	le32(header + 2, (uint32_t)enc_bmp_size(im));
	le32(header + 10, ENC_BMP_HEADER);
	le32(header + 14, 40);
	le32(header + 18, w);
	le32(header + 22, im->height);
	header[26] = 1;
	header[28] = 24;
	le32(header + 34, (uint32_t)(row * im->height));
	int ret = write(ctx, header, sizeof(header));
	uint8_t *y0 = work, *y1 = y0 + w, *cb = y1 + w, *cr = cb + w / 2;
	uint8_t *out = cr + w / 2;
	memset(out, 0, 2 * row);
	for (unsigned p = im->height / 2u; !ret && p-- > 0;) {
		im->pair(im->ctx, p, y0, y1, cb, cr);
		bgr_row(y1, cb, cr, w, out);
		bgr_row(y0, cb, cr, w, out + row);
		ret = write(ctx, out, 2 * row);
	}
	return ret;
}
