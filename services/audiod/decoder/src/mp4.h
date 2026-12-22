/* SPDX-License-Identifier: MIT */
/*
 * MP4/M4A audio track demuxer. The sample tables stay in the file: they are read on demand
 * through small caches, so an hour-long file costs no more RAM than a short one.
 */
#ifndef FW89_AUDIOD_MP4_H
#define FW89_AUDIOD_MP4_H

#include <stdbool.h>
#include <stdint.h>

#include "internal.h"

#define MP4_ASC_MAX 64

enum {
	MP4_CODEC_NONE = 0,
	MP4_CODEC_AAC, /* mp4a with MPEG-4 or MPEG-2 AAC */
	MP4_CODEC_OTHER,
};

/* An entry cache over one table in the file. */
struct mp4_table {
	uint64_t off;   /* first entry */
	uint32_t n;     /* entries */
	uint8_t esize;  /* bytes per entry */
	uint32_t first; /* index of buf[0] */
	uint32_t count; /* entries in buf */
	bool error;     /* the last read failed */
	uint8_t buf[192];
};

struct mp4_track {
	uint8_t codec;
	uint8_t oti; /* esds objectTypeIndication */
	uint8_t channels;
	uint32_t sample_rate; /* from the sample entry */
	uint8_t asc[MP4_ASC_MAX];
	uint32_t asc_len;
	uint32_t timescale;       /* media (mdhd) */
	uint64_t duration;        /* media units */
	uint32_t movie_timescale; /* mvhd */
	int64_t edit_start;       /* media units skipped at the start (priming), 0 if none */
	uint64_t edit_duration;   /* movie units played, 0 if no edit list */
	uint32_t samples;         /* stsz count */
	uint32_t fixed_size;      /* stsz sample_size, 0 when each sample has its own */
	uint32_t max_size;        /* largest sample seen while scanning (0 = not known) */
	struct mp4_table stts, stsc, stsz, stco;
};

/* Finds the first sound track. DEC_OK, or DEC_ERR_FORMAT / _UNSUPPORTED / _CORRUPT / _IO. */
int mp4_open_track(const struct dec_reader *rd, uint64_t size, struct mp4_track *t);

/* Position in the sample tables. */
struct mp4_cursor {
	uint32_t sample;
	uint32_t chunk;     /* 0-based */
	uint32_t in_chunk;  /* sample index within the chunk */
	uint32_t per_chunk; /* samples in this chunk */
	uint32_t stsc_i;    /* stsc entry that covers chunk */
	uint32_t stsc_next; /* first chunk (0-based) of the next stsc entry, or UINT32_MAX */
	uint64_t off;       /* file offset of the current sample */
};

/* Moves the cursor to a sample. false on a table error or past the end. */
bool mp4_seek_sample(
        const struct dec_reader *rd, struct mp4_track *t, struct mp4_cursor *c, uint32_t sample);
/* Whether the last read of a table failed, not the table: what a false below means then. */
bool mp4_read_failed(const struct mp4_track *t);
/* The current sample's offset and size; advances. false at the end or on an error. */
bool mp4_next(const struct dec_reader *rd, struct mp4_track *t, struct mp4_cursor *c, uint64_t *off,
        uint32_t *size);
/* The sample that contains media time `when`, and that sample's start time. */
bool mp4_sample_at(const struct dec_reader *rd, struct mp4_track *t, uint64_t when,
        uint32_t *sample, uint64_t *start);

#endif
