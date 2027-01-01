/* SPDX-License-Identifier: MIT */
/* The picture decoders' shared parts (mediad/picture.h): the file reader, the scaler and the
   decoders' entry points. */
#ifndef FW89_PIC_INTERNAL_H
#define FW89_PIC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mediad/picture.h"

/* A range of a file, read through a buffer; the decoding's progress follows its position. */
struct pic_src {
	int fd; /* -1: mem holds the range */
	const uint8_t *mem;
	uint64_t base, size; /* the range: the whole file, or an ICO's entry */
	uint64_t pos;        /* of buf[0], from base */
	uint32_t len, at;    /* bytes in buf, the next one */
	bool failed;         /* a read failed: -EIO */
	bool cancelled;
	const struct pic_opts *o;
	unsigned shown; /* the last progress passed on, per mille */
	bool by_bytes;  /* progress follows the position (decoders without rows of their own) */
	bool looking;   /* ahead of the decode: only asks whether it is cancelled */
	uint8_t *buf;   /* head, or big once a second piece is read */
	uint8_t *big;
	bool want_ahead;         /* set by a decoder that reads its file through once */
	struct pic_ahead *ahead; /* the thread reading the next piece */
	uint8_t head[2048];      /* enough for a probe */
};

/* The most the card's driver reads with one command: 31 sectors. */
#define PSRC_CHUNK (31u * 512u)

void psrc_init(struct pic_src *s, int fd, uint64_t base, uint64_t size, const struct pic_opts *o);
/* Before the file is closed: ends the thread reading ahead. */
void psrc_free(struct pic_src *s);
/* Up to n bytes; fewer only at the end of the range or on failure (failed, cancelled set). */
size_t psrc_read(struct pic_src *s, void *dst, size_t n);
/* The next bytes in place, at most max of them, in *p until the next call that reads or seeks; 0 at
   the end or on failure. */
size_t psrc_take(struct pic_src *s, const uint8_t **p, size_t max);
/* A byte, or -1 at the end. */
int psrc_byte(struct pic_src *s);
bool psrc_skip(struct pic_src *s, uint64_t n);
bool psrc_seek(struct pic_src *s, uint64_t pos);
uint64_t psrc_tell(const struct pic_src *s);
/* Passes on progress (0-1000); false once cancelled. */
bool psrc_progress(struct pic_src *s, unsigned permille);
/* The error for a decoder's failure: -ECANCELED, -EIO, else bad. */
int psrc_error(const struct pic_src *s, int bad);

struct pic_rect {
	uint32_t x, y, w, h;
};

/* A target column's sources: whole pixels, and the shares of the one before and after them, which
   its neighbours have the rest of. */
struct pic_col {
	uint16_t whole;
	uint8_t first, last;
};

/* Scales rows of a sw x sh picture, or of its part crop (NULL: all), into tw x th RGB565 (no
   larger than the part): a target pixel is the mean of the sources under it by area, in steps of
   1/2^bits of a source pixel. Every source row is passed in; those outside crop are dropped. */
struct pic_sink {
	uint32_t sw, sh, tw, th; /* sw, sh: the part's */
	uint32_t x0, y0, src_y;  /* the part's corner; the next row passed in */
	uint16_t *out;
	uint32_t *acc, *next; /* tw * 3 sums of the target row being made, and of the one after */
	struct pic_col *cols;
	unsigned bits;
	uint32_t y;    /* the next source row */
	uint32_t oy;   /* the target row in acc */
	uint32_t from; /* its edges in the source, in steps */
	uint32_t to;
	uint8_t bg[3];
	bool flip; /* the rows come from the bottom up */
};

int psink_init(struct pic_sink *k, uint32_t sw, uint32_t sh, const struct pic_rect *crop,
        uint32_t tw, uint32_t th, uint32_t bg, uint16_t *out);
/* The next source row: sw pixels of RGB (bpp 3) or RGBA (bpp 4, blended over bg). */
void psink_row(struct pic_sink *k, const uint8_t *px, unsigned bpp);
/* After psink_init: the rows of the sh high picture come from the bottom up. */
void psink_flip(struct pic_sink *k, uint32_t sh);
void psink_free(struct pic_sink *k);
/* Every source row is in. */
static inline bool psink_done(const struct pic_sink *k) {
	return k->y >= k->sh;
}

/* The heap a sink takes. */
static inline size_t psink_heap(uint32_t tw) {
	return (size_t)tw * (6 * sizeof(uint32_t) + sizeof(struct pic_col));
}

/* Whether the heap has n bytes beside PIC_RESERVE now. */
bool pic_room(uint64_t n);

/* What a probe found besides struct pic_info, for the decoders. */
struct pic_extra {
	/* JPEG: the Exif thumbnail (a JPEG) in the file; len 0: none. */
	uint32_t thumb_off, thumb_len;
	bool ico_png;               /* ICO: the chosen entry is a PNG, else a DIB */
	uint32_t ico_off, ico_size; /* ICO: the chosen entry's data */
	uint16_t ico_bpp;
};

/* One decoding: the file, the picture and where its copy goes. */
struct pic_job {
	struct pic_src *src;
	const struct pic_opts *o;
	struct pic_info info;
	struct pic_extra ex;
	struct pic *p; /* p->px is tw x th, allocated */
	uint32_t tw, th;
	const struct pic_rect *crop; /* the part decoded, in the picture's pixels; NULL: all */
	struct pic_rect crop_at;
};

/* The heap a JPEG decode may take at most (a progressive one's coefficients, mostly). */
#define PIC_JPEG_HEAP (16u * 1024u * 1024u)

/* The decoders: the first frame into job->p->px. 0 or a negative errno. */
int pic_jpeg(struct pic_job *j);
int pic_png(struct pic_job *j);
int pic_webp(struct pic_job *j);
int pic_wbmp(struct pic_job *j);
int pic_ico(struct pic_job *j);
/* Uncompressed BMP, TGA and PNM by the row; -ENOTSUP for a kind it leaves to pic_stb. */
int pic_raw(struct pic_job *j);
/* stb_image: BMP, TGA, PNM. */
int pic_stb(struct pic_job *j);
/* GIF (gif.c), frame by frame. */
int pic_gif_open(struct pic_job *j);
int pic_gif_next(struct pic *p);
void pic_gif_close(struct pic *p);

/* What the source is (probe.c); name, if not NULL, decides for formats without a signature (TGA).
 */
int pic_probe_src(struct pic_src *s, const char *name, struct pic_info *info, struct pic_extra *ex);

/* Big-endian and little-endian fields. */
static inline uint32_t pic_be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint16_t pic_be16(const uint8_t *p) {
	return (uint16_t)(p[0] << 8 | p[1]);
}
static inline uint32_t pic_le32(const uint8_t *p) {
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static inline uint16_t pic_le16(const uint8_t *p) {
	return (uint16_t)(p[1] << 8 | p[0]);
}

#endif
