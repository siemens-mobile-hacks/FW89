/* SPDX-License-Identifier: MIT */
/*
 * The library index: one binary file (one file costs less on /data than many, architecture §6), built
 * by mediad and read in place by mediad and its clients. Bus messages carry ids (msg.h); names
 * are read from this file with the reader below, so no message has to carry a string.
 *
 * Layout (little endian): struct mdx_header, then the sections it lists, each 4-byte aligned.
 * Table entries are fixed-size records; views are arrays of uint32_t ids; strings are UTF-8,
 * NUL-terminated, addressed by their offset in the string section (offset 0 is "").
 * Id 0 of the artist, album and genre tables is "unknown" (an empty name).
 */
#ifndef FW89_MEDIAD_INDEX_H
#define FW89_MEDIAD_INDEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MDX_MAGIC    "FW89MDX"
#define MDX_VERSION  3 /* 2: the path hash ignores case. 3: MDX_S_VIDEOS */
#define MDX_NONE     UINT32_MAX
#define MDX_PATH_MAX 512

enum mdx_table {
	MDX_T_TRACKS,
	MDX_T_ARTISTS,
	MDX_T_ALBUMS,
	MDX_T_GENRES,
	MDX_T_FOLDERS,
	MDX_T_PLAYLISTS,
	MDX_T_COUNT
};

enum mdx_section {
	MDX_S_TRACKS,
	MDX_S_ARTISTS,
	MDX_S_ALBUMS,
	MDX_S_GENRES,
	MDX_S_FOLDERS,
	MDX_S_PLAYLISTS,
	MDX_S_V_SONGS,       /* track ids by title */
	MDX_S_V_ARTISTS,     /* artist ids by name, unknown last, only artists with tracks */
	MDX_S_V_ALBUMS,      /* album ids by name, then artist */
	MDX_S_V_GENRES,      /* genre ids by name, unknown last */
	MDX_S_V_FOLDERS,     /* folder ids by path */
	MDX_S_V_PLAYLISTS,   /* playlist ids by name */
	MDX_S_ALBUM_TRACKS,  /* grouped by album: disc, track number, title */
	MDX_S_ARTIST_ALBUMS, /* grouped by artist: album ids by year, then name */
	MDX_S_GENRE_TRACKS,  /* grouped by genre: artist, album, disc, track number */
	MDX_S_FOLDER_TRACKS, /* grouped by folder: file name */
	MDX_S_PATH_HASH,     /* open addressing, track id + 1 per bucket, 0 empty */
	MDX_S_STRINGS,
	MDX_S_VIDEOS, /* struct mdx_video, in the order of the scan */
	MDX_S_COUNT
};

struct mdx_header {
	char magic[8];
	uint32_t version;
	uint32_t header_size;
	uint32_t generation;
	uint32_t flags;
	uint32_t count[MDX_T_COUNT];
	struct {
		uint32_t off, size;
	} sec[MDX_S_COUNT];
};

/* Bits of mdx_track.flags. */
enum {
	MDX_TF_TITLE_FROM_NAME = 1u << 0, /* no title tag: the file name without extension */
	MDX_TF_COVER_EMBEDDED = 1u << 1,
	MDX_TF_COVER_FOLDER = 1u << 2, /* cover.jpg, folder.jpg, ... next to the file */
	MDX_TF_DAMAGED = 1u << 3,      /* tags were partly unreadable */
	MDX_TF_UNREADABLE = 1u << 4,   /* no known format; the player will skip it */
	MDX_TF_RETRY = 1u << 5,        /* it or its picture failed for now: read again at the next scan */
};

struct mdx_track {
	uint32_t title;  /* string */
	uint32_t name;   /* string: the file name */
	uint32_t folder; /* folder id */
	uint32_t artist; /* artist id */
	uint32_t album;  /* album id */
	uint32_t genre;  /* genre id */
	uint32_t size;   /* bytes */
	uint32_t mtime;  /* seconds since the epoch, on local_root in local time */
	uint32_t duration_ms;
	uint32_t cover; /* thumbnail key (thumbs.h), 0 for none */
	uint16_t year;
	uint16_t bitrate_kbps;
	uint16_t track_no;
	uint8_t disc_no;
	uint8_t format; /* enum tags_format */
	uint16_t flags; /* MDX_TF_* */
	uint16_t tag_types;
};

struct mdx_artist {
	uint32_t name;
	uint32_t first, count; /* range in MDX_S_ARTIST_ALBUMS */
	uint32_t tracks;
};

struct mdx_album {
	uint32_t name;
	uint32_t artist;       /* artist id: the album artist, else the first track's artist */
	uint32_t first, count; /* range in MDX_S_ALBUM_TRACKS */
	uint32_t cover;
	uint32_t duration_ms;
	uint16_t year;
	uint16_t reserved;
};

struct mdx_genre {
	uint32_t name;
	uint32_t first, count; /* range in MDX_S_GENRE_TRACKS */
};

struct mdx_folder {
	uint32_t path;         /* string: absolute path without a trailing slash */
	uint32_t first, count; /* range in MDX_S_FOLDER_TRACKS */
};

struct mdx_playlist {
	uint32_t path; /* string: absolute path of the .m3u/.m3u8 file */
	uint32_t name; /* string: file name without extension */
};

/* An .mp4 that isn't sound alone: the next scan leaves it out without opening it. */
struct mdx_video {
	uint32_t path; /* mdx_path_hash() */
	uint32_t size, mtime;
};

enum mdx_view {
	MDX_V_SONGS,
	MDX_V_ARTISTS,
	MDX_V_ALBUMS,
	MDX_V_GENRES,
	MDX_V_FOLDERS,
	MDX_V_PLAYLISTS,
	MDX_V_ARTIST_ALBUMS, /* parent: artist id */
	MDX_V_ALBUM_TRACKS,  /* parent: album id */
	MDX_V_GENRE_TRACKS,  /* parent: genre id */
	MDX_V_FOLDER_TRACKS, /* parent: folder id */
	MDX_V_COUNT
};

/* An open index. The cache keeps paging and string reads to few preads. */
struct mdx {
	int fd;
	uint64_t file_size;
	struct mdx_header h;
	uint32_t cache_off, cache_len;
	uint8_t cache[512];
};

enum {
	MDX_OK = 0,
	MDX_ERR_IO = -1,
	MDX_ERR_FORMAT = -2,
	MDX_ERR_RANGE = -3,
};

int mdx_open(struct mdx *x, const char *path);
void mdx_close(struct mdx *x);
bool mdx_is_open(const struct mdx *x);

uint32_t mdx_count(const struct mdx *x, enum mdx_table table);
/* Items in a view; MDX_NONE parent for the top-level views. */
uint32_t mdx_view_count(struct mdx *x, enum mdx_view view, uint32_t parent);
/* Copies up to n ids from position offset; returns how many. */
uint32_t mdx_view_page(struct mdx *x, enum mdx_view view, uint32_t parent, uint32_t offset,
        uint32_t n, uint32_t *ids);
/* Position of id in the view, or MDX_NONE. Linear. */
uint32_t mdx_view_find(struct mdx *x, enum mdx_view view, uint32_t parent, uint32_t id);

int mdx_track(struct mdx *x, uint32_t id, struct mdx_track *out);
int mdx_artist(struct mdx *x, uint32_t id, struct mdx_artist *out);
int mdx_album(struct mdx *x, uint32_t id, struct mdx_album *out);
int mdx_genre(struct mdx *x, uint32_t id, struct mdx_genre *out);
int mdx_folder(struct mdx *x, uint32_t id, struct mdx_folder *out);
int mdx_playlist(struct mdx *x, uint32_t id, struct mdx_playlist *out);
int mdx_video(struct mdx *x, uint32_t i, struct mdx_video *out);

/* Copies a string (truncated on a code-point boundary); returns its length, or -1. */
int mdx_string(struct mdx *x, uint32_t off, char *buf, size_t cap);
int mdx_track_path(struct mdx *x, uint32_t id, char *buf, size_t cap);
/* Track id for an absolute path, through the path hash; as path_same() compares. */
int mdx_find_path(struct mdx *x, const char *path, uint32_t *id);

uint32_t mdx_text_hash(const char *s, uint32_t h);
/* The same for paths that path_same() takes for one. */
uint32_t mdx_path_hash(const char *s, uint32_t h);
#define MDX_HASH_INIT 2166136261u

#ifdef __cplusplus
}
#endif

#endif
