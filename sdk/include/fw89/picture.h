/* SPDX-License-Identifier: MIT */
/*
 * Picture files (the Pictures viewer; doc/pictures.md): JPEG (baseline and
 * progressive), PNG, GIF (animated), WebP (lossy and lossless, not animated), BMP, WBMP, TGA,
 * PNM (P5, P6), ICO and Siemens BMX, decoded into an RGB565 copy no larger than a box.
 *
 * Unlike the rest of the SDK, nothing here is for the UI thread: a large picture takes seconds.
 * Call it from the app's own thread (pthreads) and hand the result to the UI thread.
 *
 * Errors are negative errno values: -ENOENT, -EIO, -EINVAL (not a picture), -EBADMSG (damaged or
 * cut short; a JPEG damaged inside its picture keeps what decoded, the rest grey), -ENOTSUP (a
 * kind of the format that isn't decoded: 12-bit, lossless or hierarchical JPEG, animated WebP,
 * PNM P1-P4, RLE BMP), -EFBIG (too large to decode), -ENOMEM (no room in memory now),
 * -ECANCELED.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum fw89_picture_format {
	FW89_PICTURE_UNKNOWN,
	FW89_PICTURE_JPEG,
	FW89_PICTURE_PNG,
	FW89_PICTURE_GIF,
	FW89_PICTURE_WEBP,
	FW89_PICTURE_BMP,
	FW89_PICTURE_WBMP,
	FW89_PICTURE_TGA,
	FW89_PICTURE_PNM,
	FW89_PICTURE_ICO,
	FW89_PICTURE_BMX,
};

#define FW89_PICTURE_ANIMATED    0x01
#define FW89_PICTURE_PROGRESSIVE 0x02
#define FW89_PICTURE_INTERLACED  0x04
#define FW89_PICTURE_ALPHA       0x08 /* may be transparent */
#define FW89_PICTURE_LOSSLESS    0x10 /* WebP */
#define FW89_PICTURE_UNSUPPORTED 0x20 /* fw89_picture_open refuses it with -ENOTSUP */
/* fw89_picture_open's copy only: a JPEG too large to decode (a progressive one whose coefficients
   don't fit in memory), shown by the thumbnail in its Exif; the copy is at most its size. */
#define FW89_PICTURE_PREVIEW 0x40

#define FW89_STRUCT_V_PICTURE_INFO 1
struct fw89_picture_info {
	uint8_t format; /* enum fw89_picture_format */
	uint8_t flags;  /* FW89_PICTURE_* */
	uint8_t turns;  /* a JPEG's Exif orientation: quarter turns clockwise to show it upright */
	uint16_t frames;
	uint32_t w, h;
};

/* The name ends in one of the formats' extensions (.jpg, .png, .webp, ...; any case). */
bool fw89_picture_name(const char *name);
/* What the file at path is, from its contents. */
int fw89_picture_probe(const char *path, struct fw89_picture_info *info);
/* The format's name for people: "JPEG", "PNG", ... */
const char *fw89_picture_format_name(int format);

#define FW89_STRUCT_V_PICTURE_OPTS 1
struct fw89_picture_opts {
	/* The copy fits in max_w x max_h, keeping the aspect; a smaller picture keeps its size. */
	uint32_t max_w, max_h;
	uint32_t bg; /* 0xRRGGBB under transparent pixels */
	/* Called on the decoding thread with how far it is, 0-1000; false cancels. May be NULL. */
	bool (*progress)(void *ctx, unsigned permille);
	void *ctx;
	/* 0.32: only this part of the picture, in its own pixels (before an Exif turn); w or h 0:
	   all of it. The copy fits the part into the box; info stays the whole picture's. */
	struct {
		uint32_t x, y, w, h;
	} crop;
	uint32_t flags; /* 0.32: FW89_PICTURE_OPEN_* */
};

/* fw89_picture_opts.flags (0.32). PREVIEW: only a JPEG's Exif thumbnail (a camera's photo has
   one), at once, into a copy no larger than itself and the box; -ENOENT without one. NATIVE: a
   JPEG's copy at the decoder's own scale (1/8 to 8/8), the smallest that covers the box, up to
   about twice its size: faster, with no second scaling. */
#define FW89_PICTURE_OPEN_PREVIEW 0x01
#define FW89_PICTURE_OPEN_NATIVE  0x02

#define FW89_STRUCT_V_PICTURE 1
struct fw89_picture {
	struct fw89_picture_info info;
	uint16_t *px; /* w x h RGB565 */
	uint32_t w, h;
	uint32_t delay_ms; /* an animation's frame: how long it shows */
	uint32_t frame;    /* its number, from 0 */
	/* 0.25: the heap the decode took at its peak, the copy included (JPEG; 0 for the others). */
	uint32_t mem_peak;
};

/* Decodes the first frame. *out is NULL on errors. */
int fw89_picture_open(
        const char *path, const struct fw89_picture_opts *o, struct fw89_picture **out);
/* The same from len bytes at data (a picture inside an archive), which must stay until
   fw89_picture_close. */
int fw89_picture_open_mem(
        const void *data, size_t len, const struct fw89_picture_opts *o, struct fw89_picture **out);
/* An animation's next frame into px (the first again after the last); 0 or an error. Nothing for
   a still picture. */
int fw89_picture_next(struct fw89_picture *p);
void fw89_picture_close(struct fw89_picture *p);
