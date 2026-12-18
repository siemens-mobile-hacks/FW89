/* SPDX-License-Identifier: MIT */
#include "jpeg.h"

#include <stdlib.h>

#include "fw89_jpeg.h"
#include "inflate.h"

/* The heap one decode may take beside the pixels (a progressive JPEG's coefficients). */
#define HEAP    (4u * 1024u * 1024u)
#define RESERVE (512u * 1024u)

/* One decode, on the heap: what the error path reads after the longjmp is never a local. */
struct jdec {
	struct jpeg_decompress_struct ci;
	struct fw89_jpeg_err e;
	uint8_t *row;
};

int java_jpeg_decode(const uint8_t *data, size_t len, uint32_t *pixels, int *w, int *h) {
	struct jdec *d;
	volatile int ret = -1;

	if (len < 4 || data[0] != 0xFF || data[1] != 0xD8)
		return -1;
	if (!(d = calloc(1, sizeof(*d))))
		return -1;
	d->ci.err = fw89_jpeg_err(&d->e, HEAP, RESERVE);
	if (fw89_jpeg_setjmp(&d->e)) {
		ret = -1;
		goto out;
	}
	jpeg_create_decompress(&d->ci);
	jpeg_mem_src(&d->ci, data, (unsigned long)len);
	jpeg_read_header(&d->ci, TRUE);
	if (d->ci.jpeg_color_space == JCS_CMYK || d->ci.jpeg_color_space == JCS_YCCK)
		goto out;
	if (!pixels) {
		*w = (int)d->ci.image_width;
		*h = (int)d->ci.image_height;
		ret = 0;
		goto out;
	}
	if ((int)d->ci.image_width != *w || (int)d->ci.image_height != *h)
		goto out;
	d->ci.out_color_space = JCS_RGB;
	jpeg_start_decompress(&d->ci);
	if (java_native_sample)
		java_native_sample();
	if (!(d->row = malloc((size_t)*w * 3)))
		goto out;
	while (d->ci.output_scanline < d->ci.output_height) {
		uint32_t *o = pixels + (size_t)d->ci.output_scanline * (size_t)*w;
		JSAMPROW r = d->row;
		jpeg_read_scanlines(&d->ci, &r, 1);
		for (int x = 0; x < *w; x++)
			o[x] = 0xFF000000u | (uint32_t)r[x * 3] << 16 | (uint32_t)r[x * 3 + 1] << 8 |
			       r[x * 3 + 2];
	}
	ret = 0;
out:
	jpeg_destroy_decompress(&d->ci);
	free(d->row);
	free(d);
	return ret;
}
