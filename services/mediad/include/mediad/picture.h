/* SPDX-License-Identifier: MIT */
/*
 * Picture files for showing (the Pictures viewer, the wallpaper): JPEG, PNG, GIF (animated),
 * WebP, BMP, WBMP, TGA, PNM and ICO, decoded into a copy no larger than a box, as RGB565
 * (doc/pictures.md). The decoders read the file in pieces and scale on the fly where
 * the format lets them (JPEG with its 1/8..8/8 scaling, PNG that isn't interlaced, WBMP); the
 * others are decoded whole first, after a check that the memory is there. A progressive JPEG
 * needs its coefficients whole; when they don't fit, its Exif thumbnail stands in (PIC_F_PREVIEW).
 * POSIX only; the calls run on the caller's thread, which should not be the UI's for a large
 * picture.
 *
 * Errors are negative errno values: -ENOENT (no file), -EIO, -EINVAL (not a picture this knows),
 * -EBADMSG (damaged or cut short before the picture starts; a JPEG damaged
 * later keeps what decoded), -ENOTSUP (a kind of the format not decoded here: 12-bit, lossless or
 * hierarchical JPEG, animated WebP), -EFBIG (over the limits below), -ENOMEM, -ECANCELED.
 */
#ifndef FW89_MEDIAD_PICTURE_H
#define FW89_MEDIAD_PICTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Write packed top-down RGB565 rows as a lossless RGB PNG. The caller owns fd. */
int pic_write_png(int fd, const uint16_t *pixels, unsigned w, unsigned h);

enum pic_format {
	PIC_UNKNOWN,
	PIC_JPEG,
	PIC_PNG,
	PIC_GIF,
	PIC_WEBP,
	PIC_BMP,
	PIC_WBMP,
	PIC_TGA,
	PIC_PNM,
	PIC_ICO,
	PIC_BMX,
};

#define PIC_F_ANIMATED    0x01 /* GIF with more than one frame (WebP: not decoded) */
#define PIC_F_PROGRESSIVE 0x02 /* JPEG */
#define PIC_F_INTERLACED  0x04 /* PNG (Adam7), GIF */
#define PIC_F_ALPHA       0x08 /* can be transparent */
#define PIC_F_LOSSLESS    0x10 /* WebP */
#define PIC_F_UNSUPPORTED 0x20 /* a kind of the format pic_open refuses with -ENOTSUP */
#define PIC_F_PREVIEW                                                      \
	0x40 /* pic_open's copy: a JPEG too large to decode, shown by its Exif \
	        thumbnail (the copy is the thumbnail's size at most) */

/* Limits. A picture decoded row by row may have up to PIC_STREAM_MAX_PIXELS; one decoded whole up
   to PIC_WHOLE_MAX_PIXELS, and only while the heap has room for it beside PIC_RESERVE. */
#define PIC_MAX_SIDE          16384u
#define PIC_STREAM_MAX_PIXELS (64u * 1024u * 1024u)
#define PIC_WHOLE_MAX_PIXELS  (4u * 1024u * 1024u)
#define PIC_RESERVE           (1536u * 1024u)

struct pic_info {
	uint8_t format;  /* enum pic_format */
	uint8_t flags;   /* PIC_F_* */
	uint8_t turns;   /* JPEG's Exif orientation as quarter turns clockwise to show it upright */
	uint16_t frames; /* GIF: the frames (65535 at most counted); 1 otherwise */
	uint32_t w, h;
};

/* What a file is, from its first bytes and headers (not from its name). Counting an animated GIF's
   frames reads the whole file. */
int pic_probe(const char *path, struct pic_info *info);
/* The same as PIC_OPEN_STILL opens it, from the file's beginning alone. */
int pic_probe_still(const char *path, struct pic_info *info);

struct pic_opts {
	/* The copy fits in max_w x max_h, keeping the aspect ratio; a smaller picture keeps its size.
	 */
	uint32_t max_w, max_h;
	uint32_t bg; /* 0xRRGGBB under transparent pixels */
	/* Called now and then from the decoding thread with how far it is (0-1000); returning false
	   cancels (-ECANCELED). May be NULL. */
	bool (*progress)(void *ctx, unsigned permille);
	void *ctx;
	/* Only this part of the picture, in its own pixels (before an Exif turn); w or h 0: all of
	   it. The copy fits the part into the box; pic.info stays the whole picture's. */
	struct {
		uint32_t x, y, w, h;
	} crop;
	uint32_t flags; /* PIC_OPEN_* */
};

/* pic_opts.flags. PREVIEW: only a JPEG's Exif thumbnail, into a copy no larger than itself and
   the box; -ENOENT for a picture without one. NATIVE: a JPEG's copy at the decoder's own M/8
   scale, the smallest that covers the box (up to twice the box), so no second scaling.
   STILL: a GIF's first frame as a picture of its own (frames 1, no PIC_F_ANIMATED), without reading
   on for others. THUMB: a JPEG's Exif thumbnail if it has one, else the picture; the box is for
   the copy turned upright (info.turns). */
#define PIC_OPEN_PREVIEW 0x01
#define PIC_OPEN_NATIVE  0x02
#define PIC_OPEN_STILL   0x04
#define PIC_OPEN_THUMB   0x08

struct pic {
	struct pic_info info;
	uint16_t *px; /* w x h, RGB565 */
	uint32_t w, h;
	uint32_t delay_ms; /* an animation's frame: how long it shows */
	uint32_t frame;    /* its number, from 0 */
	uint32_t mem_peak; /* JPEG: the heap the decode took at its peak, the copy included; else 0 */
	void *priv;
};

/* Decodes the first frame. *out is NULL on errors. */
int pic_open(const char *path, const struct pic_opts *o, struct pic **out);
/* The same from len bytes at data, which must stay until pic_close. */
int pic_open_mem(const void *data, size_t len, const struct pic_opts *o, struct pic **out);
/* An animation's next frame into px (the first again after the last). 0 or an error. */
int pic_next(struct pic *p);
void pic_close(struct pic *p);

/* The size of the copy of a w x h picture in a box (pic_opts.max_w, max_h). */
void pic_fit(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h, uint32_t *tw, uint32_t *th);

#ifdef __cplusplus
}
#endif

#endif
