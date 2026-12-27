/* SPDX-License-Identifier: MIT */
#ifndef FW89_MEDIAD_INTERNAL_H
#define FW89_MEDIAD_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mediad/index.h"
#include "mediad/mediad.h"
#include "mediad/thumbs.h"
#include "tags/tags.h"

/* Every allocation of mediad and of the decoders it uses goes through these, so that its
 * memory use can be measured (mediad_mem_stats). */
void *md_alloc(size_t n);
void *md_calloc(size_t n, size_t size);
void *md_realloc(void *p, size_t n);
void md_free(void *p);

/* Index builder */
struct mdxb;

struct mdxb_entry {
	const char *folder; /* absolute, without a trailing slash */
	const char *name;
	const char *title, *artist, *album_artist, *album, *genre; /* UTF-8; "" when unknown */
	uint32_t size, mtime, duration_ms, cover;
	uint16_t year, bitrate_kbps, track_no, flags, tag_types;
	uint8_t disc_no, format;
};

struct mdxb *mdxb_new(uint32_t max_tracks);
void mdxb_free(struct mdxb *b);
/* 0, or -1 when out of memory, past max_tracks or (a playlist) too long a path. */
int mdxb_add(struct mdxb *b, const struct mdxb_entry *e);
int mdxb_add_playlist(struct mdxb *b, const char *folder, const char *name);
uint32_t mdxb_tracks(const struct mdxb *b);
/* An allocation failed while adding: the builder is incomplete and mdxb_write refuses it. */
bool mdxb_out_of_memory(const struct mdxb *b);
struct mdxb_remap {
	struct mdx *old;
	const uint32_t *items;
	uint32_t count;
	uint32_t *ids; /* new track ids in the old queue's base order */
};

/* Replaces path with the index (lib/safefile, D28). Nothing can be added after. */
int mdxb_write(struct mdxb *b, const char *path, uint32_t generation, struct mdxb_remap *remap);
/* Covers in use, sorted, for the pack's compaction; *n set. Owned by the builder. */
const uint32_t *mdxb_covers(struct mdxb *b, uint32_t *n);

/* Thumbnails: decoding and the pack writer (the reader is in thumbs.h). */
struct md_thumb_cfg {
	uint16_t sizes[MDT_SIZES];
	uint32_t bg; /* 0xRRGGBB under transparent PNG pixels */
	uint32_t png_max_pixels;
	uint32_t jpeg_max_pixels; /* after the decoder's own 1/2..1/8 scaling */
	uint32_t max_input;       /* bytes of a compressed picture */
};

/* Reads compressed bytes; returns the count, 0 at the end, -1 on error. */
typedef long (*md_read_fn)(void *ctx, void *buf, size_t n);

/* Decodes a JPEG or PNG of size bytes (0 if unknown) and writes MDT_SIZES square RGB565 images
 * (centre-cropped) into out, laid out one after the other. Returns 0 or a negative MDT_ERR_*. */
int md_thumb_decode(const struct md_thumb_cfg *cfg, int mime, size_t size, md_read_fn read,
        void *ctx, uint16_t *out);
size_t md_thumb_pixels(const struct md_thumb_cfg *cfg);

/* A song's picture (pic: where tags_read() found it) or a picture's own file (pic NULL). */
struct md_cover {
	bool tagged;
	struct tags_picture_stream ps;
	struct tags_io io;
	struct tags_picture pic;
	int fd, mime;
	uint32_t size, left;
	bool io_error; /* the file couldn't be read, unlike a picture cut short */
	bool retry;    /* no cover now, but the picture may be fine */
};

/* The struct stays where it is until md_cover_close(). */
bool md_cover_open(struct md_cover *c, const char *path, const struct tags_picture *pic);
/* A hash of the picture's bytes, 0 when it can't be read. */
uint32_t md_cover_key(struct md_cover *c);
/* As md_thumb_decode(). */
int md_cover_decode(struct md_cover *c, const struct md_thumb_cfg *cfg, uint16_t *out);
void md_cover_close(struct md_cover *c);
/* Which of a folder's pictures is its cover: the lowest; MD_COVER_NAMES is none. */
#define MD_COVER_NAMES 9
int md_cover_rank(const char *name);

bool mdt_prepare_append(struct mdt *t, const char *path);
int mdt_append(const char *path, const uint16_t sizes[MDT_SIZES], uint32_t key,
        const uint16_t *pixels, size_t n_pixels);
/* Rewrites the pack keeping only the given keys (sorted). */
int mdt_compact(const char *path, const uint32_t *keep, uint32_t n);
/* A whole pack: its header and records up to the end of the file (a compaction not cut short). */
bool mdt_complete(const char *path);

/* Playlists */
typedef int (*md_playlist_cb)(void *ctx, const char *path);
/* Calls cb for each entry, resolved to an absolute POSIX path. Returns entries seen or -1. */
int md_playlist_read(const char *path, uint8_t legacy, md_playlist_cb cb, void *ctx);
/* Normalises path in place: "." and ".." removed, duplicate slashes dropped. False if it
 * escapes the root or isn't absolute. */
bool md_path_normalize(char *path);

/* pread(2) for struct tags_io, with ctx pointing to the descriptor. */
#include <sys/types.h>
ssize_t md_fd_pread(void *ctx, void *buf, size_t n, uint64_t off);

/* Hashing for cover keys. */
uint32_t md_fnv(uint32_t h, const void *data, size_t n);

#endif
