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
	uint8_t buf[4096];
};

/* One decode, on the heap: what the error path reads after the longjmp is never a local. */
struct jdec {
	struct jpeg_decompress_struct ci;
	struct fw89_jpeg_err e;
	struct jsrc src;
	struct pic_sink k;
	bool sink;
	uint8_t *row, *rgb;
	bool cmyk, adobe;
	uint32_t sw, sh;
};

static void src_init(j_decompress_ptr ci) {
	(void)ci;
}

static boolean src_fill(j_decompress_ptr ci) {
	struct jsrc *j = (struct jsrc *)ci->src;
	size_t n = psrc_read(j->s, j->buf, sizeof(j->buf));
	if (j->s->failed || j->s->cancelled)
		fw89_jpeg_fail((j_common_ptr)ci, JERR_INPUT_EOF);
	if (!n) {
		/* Cut short: an end marker, and libjpeg fills the rest in. */
		WARNMS(ci, JWRN_JPEG_EOF);
		j->buf[0] = 0xFF;
		j->buf[1] = JPEG_EOI;
		n = 2;
	}
	j->pub.next_input_byte = j->buf;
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

/* The smallest M/8 (M 1-8) at which w x h still covers tw x th. */
static unsigned scale_for(uint32_t w, uint32_t h, uint32_t tw, uint32_t th) {
	unsigned m = 1;
	while (m < 8 && ((uint64_t)w * m + 7) / 8 < tw)
		m++;
	while (m < 8 && ((uint64_t)h * m + 7) / 8 < th)
		m++;
	return m;
}

static void to_rgb(struct jdec *d) {
	const uint8_t *in = d->row;
	uint8_t *o = d->rgb;
	for (uint32_t x = 0; x < d->sw; x++, in += 4, o += 3) {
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

/* Decodes the source into the job's copy: the picture into tw x th, or its thumbnail (preview)
   into what fits in tw x th of its own size, which becomes the copy's. */
static int decode(struct pic_job *j, bool preview, size_t *peak) {
	struct pic_src *s = j->src;
	uint32_t tw = j->tw, th = j->th;
	struct jdec *d = calloc(1, sizeof(*d));
	volatile int ret = 0;
	if (!d)
		return -ENOMEM;
	d->ci.err = fw89_jpeg_err(&d->e, PIC_JPEG_HEAP, PIC_RESERVE);
	if (fw89_jpeg_setjmp(&d->e)) {
		if (d->sink && d->k.y && !s->cancelled && !s->failed) {
			/* Damaged part way: the rows decoded stay, the rest is grey. */
			memset(d->rgb, 128, (size_t)d->sw * 3);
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
	if (preview) {
		pic_fit(d->ci.image_width, d->ci.image_height, j->tw, j->th, &tw, &th);
		if (tw > j->tw || th > j->th)
			fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_IMAGE_TOO_BIG);
		j->p->w = tw;
		j->p->h = th;
	}
	d->cmyk = d->ci.jpeg_color_space == JCS_CMYK || d->ci.jpeg_color_space == JCS_YCCK;
	d->adobe = d->ci.saw_Adobe_marker;
	d->ci.out_color_space = d->cmyk ? JCS_CMYK : JCS_RGB;
	d->ci.scale_num = scale_for(d->ci.image_width, d->ci.image_height, tw, th);
	d->ci.scale_denom = 8;
	/* Below full size the box filter averages anyway. */
	d->ci.do_fancy_upsampling = d->ci.scale_num == 8;
	jpeg_calc_output_dimensions(&d->ci);
	d->sw = d->ci.output_width;
	d->sh = d->ci.output_height;
	if (d->sw < tw || d->sh < th)
		fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_IMAGE_TOO_BIG);
	if (psink_init(&d->k, d->sw, d->sh, tw, th, j->o->bg, j->p->px) != 0)
		fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_OUT_OF_MEMORY);
	d->sink = true;
	d->row = malloc((size_t)d->sw * 4);
	d->rgb = d->cmyk ? malloc((size_t)d->sw * 3) : d->row;
	if (!d->row || !d->rgb)
		fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_OUT_OF_MEMORY);
	/* A multi-scan JPEG reads the whole file in jpeg_start_decompress. */
	s->by_bytes = jpeg_has_multiple_scans(&d->ci);
	jpeg_start_decompress(&d->ci);
	s->by_bytes = false;
	while (d->ci.output_scanline < d->sh) {
		JSAMPROW r = d->row;
		if (jpeg_read_scanlines(&d->ci, &r, 1) != 1)
			fw89_jpeg_fail((j_common_ptr)&d->ci, JERR_INPUT_EOF);
		if (d->cmyk)
			to_rgb(d);
		psink_row(&d->k, d->rgb, 3);
		if (!(d->k.y & 7) && !psrc_progress(s, (unsigned)((uint64_t)d->k.y * 1000 / d->sh))) {
			ret = -ECANCELED;
			goto out;
		}
	}
out:
	*peak = d->e.peak + sizeof(*d) + (d->sink ? (size_t)tw * 16 + (size_t)d->sw * 2 : 0) +
	        (d->row ? (size_t)d->sw * (d->cmyk ? 7 : 4) : 0);
	jpeg_destroy_decompress(&d->ci);
	if (d->rgb != d->row)
		free(d->rgb);
	free(d->row);
	if (d->sink)
		psink_free(&d->k);
	free(d);
	return ret;
}

int pic_jpeg(struct pic_job *j) {
	size_t peak = 0;
	int ret = decode(j, false, &peak);
	j->p->mem_peak = (uint32_t)(peak + (size_t)j->tw * j->th * 2);
	if (ret != -EFBIG || !j->ex.thumb_len)
		return ret;
	/* Too large: the Exif thumbnail, into a copy no larger than itself. */
	struct pic_src *s = j->src;
	s->base = j->ex.thumb_off;
	s->size = j->ex.thumb_len;
	s->pos = s->len = s->at = 0;
	uint32_t w = j->p->w, h = j->p->h;
	ret = decode(j, true, &peak);
	if (peak + (size_t)j->tw * j->th * 2 > j->p->mem_peak)
		j->p->mem_peak = (uint32_t)(peak + (size_t)j->tw * j->th * 2);
	if (ret != 0) {
		j->p->w = w;
		j->p->h = h;
		return ret == -ECANCELED || ret == -EIO ? ret : -EFBIG;
	}
	j->p->info.flags |= PIC_F_PREVIEW;
	return 0;
}
