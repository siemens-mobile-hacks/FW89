/* SPDX-License-Identifier: MIT */
#ifndef FW89_AUDIOD_DECODER_INTERNAL_H
#define FW89_AUDIOD_DECODER_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audiod/decoder.h"

/* Big- and little-endian loads. */
static inline uint32_t dec_be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint16_t dec_be16(const uint8_t *p) {
	return (uint16_t)(p[0] << 8 | p[1]);
}
static inline uint64_t dec_be64(const uint8_t *p) {
	return (uint64_t)dec_be32(p) << 32 | dec_be32(p + 4);
}
static inline uint32_t dec_le32(const uint8_t *p) {
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}
static inline uint16_t dec_le16(const uint8_t *p) {
	return (uint16_t)(p[1] << 8 | p[0]);
}

static inline int16_t dec_sat16(int32_t v) {
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

/* Reads exactly n bytes at off through seek and read; false on error or short data. */
bool dec_pread(const struct dec_reader *rd, void *buf, size_t n, uint64_t off);
/* The same, returning the count read (short at the end) or -1. */
ssize_t dec_pread_some(const struct dec_reader *rd, void *buf, size_t n, uint64_t off);

/*
 * Buffered sequential input over a byte range [start, end) of a reader, for the framers
 * (MP3, ADTS, AMR, WAV). The buffer belongs to the caller.
 */
struct dec_in {
	const struct dec_reader *rd;
	uint64_t end;  /* end of the range */
	uint64_t base; /* file offset of buf[0] */
	uint32_t len;  /* valid bytes in buf */
	uint32_t pos;  /* read position in buf */
	uint32_t cap;
	bool error;
	uint8_t *buf;
};

void din_init(struct dec_in *in, const struct dec_reader *rd, uint8_t *buf, uint32_t cap,
        uint64_t start, uint64_t end);
static inline uint64_t din_tell(const struct dec_in *in) {
	return in->base + in->pos;
}
/* Moves to an absolute offset, keeping buffered bytes when they cover it. Reading starts again
 * after an error; until then it stays set. */
void din_seek(struct dec_in *in, uint64_t off);
/* Makes up to n (<= cap) bytes at the current position available at din_ptr(); returns how
 * many are (fewer only at the end of the range or on error). */
uint32_t din_need(struct dec_in *in, uint32_t n);
static inline const uint8_t *din_ptr(const struct dec_in *in) {
	return in->buf + in->pos;
}
/* Advances by n bytes (may go past the buffer). */
void din_skip(struct dec_in *in, uint64_t n);

/*
 * PCM staging shared by the frame-based backends: one decoded frame, frames still to drop
 * (encoder delay, seek pre-roll), and an optional total length (gapless end trim).
 */
struct dec_pcm {
	int16_t *buf;
	uint32_t len;   /* frames in buf */
	uint32_t pos;   /* frames already delivered from buf */
	uint8_t ch;     /* interleaved channels in buf */
	uint32_t skip;  /* frames to drop before delivering */
	uint64_t done;  /* frames delivered since the start of the stream */
	uint64_t total; /* stop after this many frames; 0 = no limit */
};

/* Delivers buffered frames to dst (NULL: counts them only); returns the count (0 when buf is
 * drained or at total). */
size_t dec_pcm_take(struct dec_pcm *p, int16_t *dst, size_t max);
static inline bool dec_pcm_ended(const struct dec_pcm *p) {
	return p->total && p->done >= p->total;
}

/*
 * A coarse seek index filled while frames are read: (frame number, file offset) every
 * `stride` frames, the stride doubling when the table is full. Lets backends without sample
 * tables seek exactly inside the part of the file already read.
 */
#define DEC_SEEKIDX_N 128
struct dec_seekidx {
	uint32_t stride; /* frames between entries */
	uint32_t n;
	uint64_t next; /* frame number of the next entry to record */
	struct {
		uint64_t frame;
		uint64_t off;
	} e[DEC_SEEKIDX_N];
};

void dec_seekidx_init(struct dec_seekidx *x, uint32_t stride);
/* Records that frame number `frame` starts at `off`; frames must come in increasing order. */
void dec_seekidx_add(struct dec_seekidx *x, uint64_t frame, uint64_t off);
/* The last entry at or before frame; false when there is none. */
bool dec_seekidx_find(
        const struct dec_seekidx *x, uint64_t frame, uint64_t *at_frame, uint64_t *at_off);

/* Bytes a backend scans forward frame by frame for an exact seek, before it estimates. */
#define DEC_SEEK_SCAN_MAX (1024u * 1024u)

/* Built-in ARM backends (compiled in when their DEC_HAVE_* is set). */
extern const struct dec_backend dec_backend_wav;
extern const struct dec_backend dec_backend_srt, dec_backend_imy;
extern const struct dec_backend dec_backend_flac;
extern const struct dec_backend dec_backend_vorbis;
extern const struct dec_backend dec_backend_amr_nb;
extern const struct dec_backend dec_backend_amr_wb;
extern const struct dec_backend dec_backend_mp3;
extern const struct dec_backend dec_backend_aac;
extern const struct dec_backend dec_backend_m4a;

#endif
