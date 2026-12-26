/* SPDX-License-Identifier: MIT */
#ifndef FW89_TAGS_INTERNAL_H
#define FW89_TAGS_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "tags/tags.h"
#include "text/text.h"

#define RD_WINDOW 1024
/* Source bytes read from a text value: enough for TAGS_TEXT_MAX bytes of UTF-8 from any
 * encoding, plus a terminator. */
#define TEXT_READ_MAX (TAGS_TEXT_MAX * 2 + 4)
/* Loop bounds for hostile files. */
#define MAX_FRAMES        4096
#define MAX_ATOMS         4096
#define MAX_ATOM_DEPTH    8
#define MAX_OGG_PAGES     1024
#define MAX_FLAC_BLOCKS   256
#define MAX_RIFF_CHUNKS   256
#define MAX_COMMENTS      1024
#define MAX_ID3V2_CHAIN   4
#define SYNC_SEARCH_BYTES (64 * 1024)

/* A window cache over tags_io. */
struct rd {
	const struct tags_io *io;
	uint64_t size;
	uint64_t base;
	uint32_t len;
	bool io_error;
	uint8_t buf[RD_WINDOW];
};

void rd_init(struct rd *r, const struct tags_io *io);
/* Copies up to n bytes at off into dst; returns the count (short at EOF or on error). */
size_t rd_read(struct rd *r, uint64_t off, void *dst, size_t n);
/* Exactly n bytes, or false. */
bool rd_get(struct rd *r, uint64_t off, void *dst, size_t n);

/* A byte source over a file range, optionally removing ID3v2 unsynchronisation. */
struct src {
	struct rd *rd;
	uint64_t pos, end;
	bool unsync;
	bool prev_ff;
};

void src_init(struct src *s, struct rd *r, uint64_t pos, uint64_t end, bool unsync);
size_t src_read(struct src *s, void *dst, size_t n);
/* Skips n decoded bytes; false if the range ended first. */
bool src_skip(struct src *s, uint64_t n);

struct ctx {
	struct rd rd;
	struct tags *t;
	struct tags_options opt;
	uint64_t id3v2_end;  /* end of the ID3v2 tags at the start of the file */
	uint64_t audio_end;  /* end of the audio, before trailing tags */
	uint64_t id3v2_tail; /* offset of an ID3v2 tag appended at the end, or 0 */
	bool has_id3v1;
	uint32_t id3_tlen_ms; /* TLEN, used when the stream gives no duration */
	int pic_rank;         /* rank of the picture in t->picture; higher wins */
};

/* Big- and little-endian loads. */
static inline uint32_t be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint32_t be24(const uint8_t *p) {
	return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}
static inline uint16_t be16(const uint8_t *p) {
	return (uint16_t)(p[0] << 8 | p[1]);
}
static inline uint64_t be64(const uint8_t *p) {
	return (uint64_t)be32(p) << 32 | be32(p + 4);
}
static inline uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static inline uint16_t le16(const uint8_t *p) {
	return (uint16_t)(p[1] << 8 | p[0]);
}
static inline uint64_t le64(const uint8_t *p) {
	return (uint64_t)le32(p + 4) << 32 | le32(p);
}
static inline uint32_t syncsafe32(const uint8_t *p) {
	return (uint32_t)(p[0] & 0x7F) << 21 | (uint32_t)(p[1] & 0x7F) << 14 |
	       (uint32_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

/* Field setters: they write only an empty field ("fill if empty"), so parsers run in order of
 * priority. A field set to an all-blank value stays empty. */
enum field {
	F_TITLE,
	F_ARTIST,
	F_ALBUM_ARTIST,
	F_ALBUM,
	F_GENRE,
	F_COUNT
};

char *field_buf(struct tags *t, enum field f, size_t *cap);
/* Converts one value; join appends to a value set by this same call sequence (multi-value
 * frames), separated by "; ". */
void set_text(struct ctx *c, enum field f, enum tx_enc enc, const uint8_t *s, size_t n);
void append_text(
        struct ctx *c, enum field f, enum tx_enc enc, const uint8_t *s, size_t n, bool first);
/* The encoding for "Latin-1" text under the options (legacy setting, UTF-8 detection). */
enum tx_enc legacy_enc(const struct ctx *c, const uint8_t *s, size_t n);
void finish_text(char *s);
/* "3/12" -> 3 and 12. */
void set_number_pair(const char *s, uint16_t *num, uint16_t *total);
void set_year(struct ctx *c, const char *s);
/* ID3 genre references: "(17)", "(17)Rock", "17", "(RX)". */
void set_genre_text(struct ctx *c, const char *s);
const char *id3_genre_name(unsigned index);
void offer_picture(struct ctx *c, const struct tags_picture *p, int rank_bonus);
enum tags_pic_mime mime_from_string(const char *s);

int id3v2_parse_at(struct ctx *c, uint64_t off, uint64_t limit, uint64_t *tag_size);
void id3v2_parse_start(struct ctx *c);
void id3v2_parse_appended(struct ctx *c);
/* Finds ID3v1, an appended ID3v2 and APEv2 at the end of the file; sets audio_end. */
void trailing_scan(struct ctx *c);
void id3v1_parse(struct ctx *c);
void mp4_parse(struct ctx *c);
void flac_parse(struct ctx *c, uint64_t off);
void ogg_parse(struct ctx *c, uint64_t off);
void wav_parse(struct ctx *c, uint64_t off);
void mpeg_parse(struct ctx *c, uint64_t off);
void adif_parse(struct ctx *c, uint64_t off);
void amr_parse(struct ctx *c, uint64_t off);
void midi_parse(struct ctx *c, uint64_t off);
void srt_parse(struct ctx *c, uint64_t off);

/* Vorbis comments: a reader over either a contiguous range (FLAC) or an Ogg packet. */
struct vc_reader {
	struct ctx *c;
	/* contiguous */
	uint64_t pos, end;
	/* Ogg */
	bool ogg;
	bool more;
	uint32_t serial;
	uint64_t page_next;
	unsigned pages;
};
size_t vc_read(struct vc_reader *r, void *dst, size_t n);
bool vc_skip(struct vc_reader *r, uint64_t n);
void vorbis_comments_parse(struct vc_reader *r);
/* Parses a FLAC picture header from a byte reader; used for the FLAC block and base64 data. */
bool flac_picture_header(const uint8_t *h, size_t n, uint32_t *type, char *mime, size_t mime_cap,
        uint32_t *header_len, uint32_t *data_len);

/* By ADTS sampling_frequency_index; 0 for the reserved ones (frame.c). */
extern const uint32_t tags_adts_rates[16];

#endif
