/* SPDX-License-Identifier: MIT */
/*
 * JPEG through libjpeg-turbo (third_party/libjpeg-turbo, fw89_jpeg.h): decoded at the smallest of
 * its M/8 scales that still covers the box and streamed a row at a time into the scaler. Every
 * kind libjpeg-turbo decodes with 8-bit samples: baseline, extended, progressive, arithmetic
 * coding, greyscale, YCbCr, RGB, CMYK and YCCK. A progressive JPEG needs all its coefficients at
 * once; when they don't fit (PIC_JPEG_HEAP, and the free heap with PIC_RESERVE to spare), its Exif
 * thumbnail is shown instead (PIC_F_PREVIEW), else -EFBIG. Damaged or cut-short data keeps what
 * decoded, the rest grey.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "fw89_jpeg.h"
#include "pic.h"

struct jsrc {
	struct jpeg_source_mgr pub;
	struct pic_src *s;
	JOCTET end[2];
};

/* One decode, on the heap: what the error path reads after the longjmp is never a local. */
struct jdec {
	struct jpeg_decompress_struct ci;
	struct fw89_jpeg_err e;
	struct jsrc src;
	struct pic_sink k;
	bool sink;
	uint8_t *row, *rgb;
	bool cmyk, adobe, native;
	uint32_t sw, sh; /* the part, at the output's scale */
	uint32_t row_w;  /* a scanline's pixels (the crop's, aligned to its iMCU column) */
	volatile uint32_t rows;
};

static void src_init(j_decompress_ptr ci) {
	(void)ci;
}

static boolean src_fill(j_decompress_ptr ci) {
	struct jsrc *j = (struct jsrc *)ci->src;
	/* In place, in large pieces: libjpeg's fast Huffman loop wants 512 bytes a block at hand. */
	const uint8_t *in = NULL;
	size_t n = psrc_take(j->s, &in, SIZE_MAX);
	if (j->s->failed || j->s->cancelled)
		fw89_jpeg_fail((j_common_ptr)ci, JERR_INPUT_EOF);
	if (!n) {
		/* Cut short: an end marker, and libjpeg fills the rest in. */
		WARNMS(ci, JWRN_JPEG_EOF);
		j->end[0] = 0xFF;
		j->end[1] = JPEG_EOI;
		in = j->end;
		n = 2;
	}
	j->pub.next_input_byte = in;
	j->pub.bytes_in_buffer = n;
	return TRUE;
}

static void src_skip(j_decompress_ptr ci, long n) {
	struct jsrc *j = (struct jsrc *)ci->src;
	if (n <= 0)
		return;
	if ((size_t)n <= j->pub.bytes_in_buffer) {
		j->pub.next_input_byte += n;
		j->pub.bytes_in_buffer -= (size_t)n;
		return;
	}
	n -= (long)j->pub.bytes_in_buffer;
	j->pub.bytes_in_buffer = 0;
	if (!psrc_skip(j->s, (uint64_t)n))
		psrc_seek(j->s, j->s->size);
}

static void src_term(j_decompress_ptr ci) {
	(void)ci;
}

/* The smallest M/8 (M 1-8) at which w x h still covers tw x th; 8 for a reduction to more than
   half, which two in a row, the second from a copy hardly larger, would blur and make uneven. */
static unsigned scale_for(uint32_t w, uint32_t h, uint32_t tw, uint32_t th) {
	unsigned m = 1;
	if (w < 2 * tw && h < 2 * th)
		return 8;
	while (m < 8 && ((uint64_t)w * m + 7) / 8 < tw)
		m++;
	while (m < 8 && ((uint64_t)h * m + 7) / 8 < th)
		m++;
	return m;
}

static void to_rgb(struct jdec *d) {
	const uint8_t *in = d->row;
	uint8_t *o = d->rgb;
	for (uint32_t x = 0; x < d->row_w; x++, in += 4, o += 3) {
		/* Adobe's CMYK is stored inverted: 255 is no ink. */
		unsigned c = in[0], m = in[1], y = in[2], k = in[3];
		if (!d->adobe) {
			c = 255 - c;
			m = 255 - m;
			y = 255 - y;
			k = 255 - k;
		}
		o[0] = (uint8_t)((c * k + 127) / 255);
		o[1] = (uint8_t)((m * k + 127) / 255);
		o[2] = (uint8_t)((y * k + 127) / 255);
	}
}

static int error_of(const struct jdec *d, const struct pic_src *s) {
	if (s->cancelled)
		return -ECANCELED;
	if (s->failed)
		return -EIO;
	if (d->e.over)
		return -EFBIG;
	switch (d->e.pub.msg_code) {
		case JERR_OUT_OF_MEMORY:
			return -ENOMEM;
		case JERR_BAD_PRECISION:
		case JERR_NOT_COMPILED:
		case JERR_ARITH_NOTIMPL:
		case JERR_SOF_UNSUPPORTED:
		case JERR_CONVERSION_NOTIMPL:
			return -ENOTSUP;
		default:
			return -EBADMSG;
	}
}

/* Decodes the source into the job's copy: the picture (or the job's part of it) into tw x th, or
   its thumbnail (preview) into what fits in tw x th of its own size, which becomes the copy's.
   At the smallest M/8 scale that covers the box, with the fast IDCT and plain upsampling (the box
   filter averages anyway); for PIC_OPEN_NATIVE straight to RGB565 at that scale, no second
   scaling. A part is cut out with jpeg_crop_scanline and jpeg_skip_scanlines. */
static int decode(struct pic_job *j, bool preview, size_t *peak) {
	struct pic_src *s = j->src;
	uint32_t tw = j->tw, th = j->th;
	struct jdec *d = calloc(1, sizeof(*d));
	volatile int ret = 0;
	if (!d)
		return -ENOMEM;
	d->ci.err = fw89_jpeg_err(&d->e, PIC_JPEG_HEAP, PIC_RESERVE);
	if (fw89_jpeg_setjmp(&d->e)) {
		if (d->native && d->rows && !s->cancelled && !s->failed) {
			for (uint32_t i = (uint32_t)d->rows * d->sw; i < d->sw * d->sh; i++)
				j->p->px[i] = 0x8410;
		} else if (d->sink && d->k.y && !s->cancelled && !s->failed) {
			/* Damaged part way: the rows decoded stay, the rest is grey. */
			memset(d->rgb, 128, (size_t)d->row_w * 3);
			while (!psink_done(&d->k))
				psink_row(&d->k, d->rgb, 3);
		} else {
			ret = error_of(d, s);
		}
		goto out;
	}
	jpeg_create_decompress(&d->ci);
	d->src.s = s;
	d->src.pub.init_source = src_init;
	d->src.pub.fill_input_buffer = src_fill;
	d->src.pub.skip_input_data = src_skip;
	d->src.pub.resync_to_restart = jpeg_resync_to_restart;
	d->src.pub.term_source = src_term;
	d->ci.src = &d->src.pub;
	jpeg_read_header(&d->ci, TRUE);
	struct pic_rect c = {0, 0, d->ci.image_width, d->ci.image_height};
	if (preview) {
		pic_fit(d->ci.image_width, d->ci.image_height, j->tw, j->th, &tw, &th);
		if (tw > j->tw || th > j->th)
			fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_IMAGE_TOO_BIG);
		j->p->w = tw;
		j->p->h = th;
	} else if (j->crop) {
		c = *j->crop;
	}
	d->cmyk = d->ci.jpeg_color_space == JCS_CMYK || d->ci.jpeg_color_space == JCS_YCCK;
	d->adobe = d->ci.saw_Adobe_marker;
	d->ci.out_color_space = d->cmyk ? JCS_CMYK : JCS_RGB;
	unsigned m = scale_for(c.w, c.h, tw, th);
	d->ci.scale_num = m;
	d->ci.scale_denom = 8;
	d->ci.dct_method = JDCT_IFAST;
	d->ci.do_fancy_upsampling = FALSE;
	/* The merged upsampler it leads to can't cut out a part. */
	if (m < 8 && !j->crop)
		fw89_jpeg_plain_chroma(&d->ci);
	jpeg_calc_output_dimensions(&d->ci);
	/* The part at the output's scale. */
	uint32_t ow = d->ci.output_width, oh = d->ci.output_height;
	uint32_t x0 = (uint32_t)((uint64_t)c.x * m / 8), y0 = (uint32_t)((uint64_t)c.y * m / 8);
	uint32_t x1 = (uint32_t)(((uint64_t)(c.x + c.w) * m + 7) / 8),
	         y1 = (uint32_t)(((uint64_t)(c.y + c.h) * m + 7) / 8);
	x1 = x1 > ow ? ow : x1;
	y1 = y1 > oh ? oh : y1;
	d->sw = x1 > x0 ? x1 - x0 : 0;
	d->sh = y1 > y0 ? y1 - y0 : 0;
	if (d->sw < tw || d->sh < th)
		fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_IMAGE_TOO_BIG);
	d->native = (j->o->flags & PIC_OPEN_NATIVE) && !preview && !d->cmyk && d->sw <= 2 * tw + 16 &&
	            d->sh <= 2 * th + 16;
	if (d->native) {
		d->ci.out_color_space = JCS_RGB565;
		d->ci.dither_mode = JDITHER_NONE;
		if (d->sw * d->sh > tw * th) {
			uint16_t *px = realloc(j->p->px, (size_t)d->sw * d->sh * 2);
			if (!px)
				fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_OUT_OF_MEMORY);
			j->p->px = px;
		}
		j->p->w = tw = d->sw;
		j->p->h = th = d->sh;
	}
	/* A multi-scan JPEG reads the whole file in jpeg_start_decompress. */
	s->by_bytes = jpeg_has_multiple_scans(&d->ci);
	jpeg_start_decompress(&d->ci);
	s->by_bytes = false;
	JDIMENSION xoff = x0, width = d->sw;
	if (d->sw < ow)
		jpeg_crop_scanline(&d->ci, &xoff, &width);
	d->row_w = width;
	uint32_t skip_x = x0 - xoff;
	if (!d->native) {
		if (psink_init(&d->k, width, d->sh, &(struct pic_rect){skip_x, 0, d->sw, d->sh}, tw, th,
		            j->o->bg, j->p->px) != 0)
			fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_OUT_OF_MEMORY);
		d->sink = true;
	}
	d->row = malloc((size_t)width * 4);
	d->rgb = d->cmyk ? malloc((size_t)width * 3) : d->row;
	if (!d->row || !d->rgb)
		fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_OUT_OF_MEMORY);
	if (y0)
		jpeg_skip_scanlines(&d->ci, y0);
	for (d->rows = 0; d->rows < d->sh; d->rows++) {
		JSAMPROW r = d->row;
		if (jpeg_read_scanlines(&d->ci, &r, 1) != 1)
			fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_INPUT_EOF);
		if (d->native) {
			memcpy(j->p->px + (size_t)d->rows * d->sw, d->row + (size_t)skip_x * 2,
			        (size_t)d->sw * 2);
		} else {
			if (d->cmyk)
				to_rgb(d);
			psink_row(&d->k, d->rgb, 3);
		}
		if (!(d->rows & 7) && !psrc_progress(s, (unsigned)((uint64_t)d->rows * 1000 / d->sh))) {
			ret = -ECANCELED;
			goto out;
		}
	}
out:
	*peak = d->e.peak + sizeof(*d) + (d->sink ? psink_heap(tw) : 0) +
	        (d->row ? (size_t)d->row_w * (d->cmyk ? 7 : 4) : 0);
	jpeg_destroy_decompress(&d->ci);
	if (d->rgb != d->row)
		free(d->rgb);
	free(d->row);
	if (d->sink)
		psink_free(&d->k);
	free(d);
	return ret;
}

/* The Exif thumbnail, into a copy no larger than itself; bad if there is none that decodes. */
static int exif_thumb(struct pic_job *j, int bad) {
	struct pic_src *s = j->src;
	const uint64_t base = s->base, size = s->size;
	const uint32_t w = j->p->w, h = j->p->h;
	size_t peak = 0;
	if (!j->ex.thumb_len)
		return bad;
	s->base = j->ex.thumb_off;
	s->size = j->ex.thumb_len;
	s->pos = s->len = s->at = 0;
	int ret = decode(j, true, &peak);
	if (peak + (size_t)j->tw * j->th * 2 > j->p->mem_peak)
		j->p->mem_peak = (uint32_t)(peak + (size_t)j->tw * j->th * 2);
	if (ret == 0) {
		j->p->info.flags |= PIC_F_PREVIEW;
		return 0;
	}
	j->p->w = w;
	j->p->h = h;
	s->base = base;
	s->size = size;
	s->pos = s->len = s->at = 0;
	return ret == -ECANCELED || ret == -EIO ? ret : bad;
}

int pic_jpeg(struct pic_job *j) {
	const uint32_t flags = j->o->flags;
	size_t peak = 0;
	int ret;
	if (flags & PIC_OPEN_PREVIEW)
		return exif_thumb(j, -ENOENT);
	if ((flags & PIC_OPEN_THUMB) && !j->crop) {
		ret = exif_thumb(j, -ENOENT);
		if (ret != -ENOENT)
			return ret;
	}
	j->src->want_ahead = true;
	ret = decode(j, false, &peak);
	j->p->mem_peak = (uint32_t)(peak + (size_t)j->p->w * j->p->h * 2);
	if (ret != -EFBIG || j->crop)
		return ret;
	return exif_thumb(j, ret); /* too large */
}
