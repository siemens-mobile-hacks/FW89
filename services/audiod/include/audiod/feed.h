/* SPDX-License-Identifier: MIT */
/*
 * A feed: a sound stream that another service writes and audiod plays as its current track
 * (AUDIOD_REQ_FEED, doc/audiod.md "Feeds"). The video player (services/video) demuxes a file
 * once and writes its sound here, framed as the file formats audiod's decoders read: ADTS for
 * AAC, native FLAC (STREAMINFO + frames), MPEG audio frames for MP3,
 * "#!AMR\n" or "#!AMR-WB\n" storage frames for AMR, and a WAV
 * header with s16 PCM for the rest. audiod opens the decoder by the feed's format without
 * probing (dec_open_known). Each FLAC put must append one or more whole frames
 * after the stream header. A short read then ends on a frame boundary.
 *
 * The feed is a byte ring in one address space: the writer keeps it filled ahead of the
 * reader, which blocks when it is empty. It is reference-counted: the creator holds one
 * reference and audiod takes one while the track uses it, so either side may let go first.
 * Thread-safe.
 */
#ifndef FW89_AUDIOD_FEED_H
#define FW89_AUDIOD_FEED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "audiod/decoder.h"
#include "audiod/flac_dsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes kept behind the furthest read, for the decoders' look-back (a resync, the AAC
 * decoder's rewind after it settles on SBR). */
#define AUDIOD_FEED_BACK 16384u
/* The bytes a decoder may wait for before it decodes (its input buffer): a writer keeps at
 * least this much queued, or ends the feed. */
#define AUDIOD_FEED_LOOKAHEAD 8192u
#define AUDIOD_FEED_FLAC_LOOKAHEAD DEC_FLAC_DSP_INPUT

struct audiod_feed;

/* Streaming WAV header for a signed 16-bit PCM feed. */
static inline void audiod_feed_pcm_header(uint8_t h[44], unsigned rate, unsigned channels) {
	memset(h, 0, 44);
	memcpy(h, "RIFF", 4);
	h[4] = 0xf0;
	memset(h + 5, 0xff, 3);
	memcpy(h + 8, "WAVEfmt ", 8);
	h[16] = 16;
	h[20] = 1;
	h[22] = channels;
	for (unsigned i = 0; i < 4; i++) {
		h[24 + i] = rate >> (8 * i);
		h[28 + i] = (rate * channels * 2) >> (8 * i);
	}
	h[32] = channels * 2;
	h[34] = 16;
	memcpy(h + 36, "data", 4);
	h[40] = 0xd0;
	memset(h + 41, 0xff, 3);
}

/* What the stream is: format is enum tags_format (TAGS_FMT_AAC, FLAC, MP3, AMR, AMR_WB or WAV). */
struct audiod_feed_info {
	uint8_t format;
	uint8_t channels;
	uint32_t sample_rate;
	uint32_t bitrate; /* bits per second, 0 when unknown */
};

/* A feed of cap bytes (more than AUDIOD_FEED_BACK + the format's lookahead); NULL without
   memory. The caller holds its one reference. */
struct audiod_feed *audiod_feed_create(size_t cap, const struct audiod_feed_info *info);
void audiod_feed_ref(struct audiod_feed *f);
/* Drops a reference; the last one frees the feed. f may be NULL. */
void audiod_feed_unref(struct audiod_feed *f);
void audiod_feed_info(const struct audiod_feed *f, struct audiod_feed_info *out);

/* Writer. put appends hdr (may be NULL) and data as one unit, or nothing: 0, -EAGAIN when the
   room is short (try after the reader moved on), -EPIPE after an abort or end. */
int audiod_feed_put(
        struct audiod_feed *f, const void *hdr, size_t hlen, const void *data, size_t len);
/* Bytes put can take now. */
size_t audiod_feed_room(struct audiod_feed *f);
/* Bytes written and not yet read. */
size_t audiod_feed_queued(struct audiod_feed *f);
/* Unread bytes past a leading header, or -EPIPE if playback was aborted. */
int audiod_feed_pending(struct audiod_feed *f, size_t header, size_t *bytes);
/* No more data: the reader gets the end once it has read the rest. */
void audiod_feed_end(struct audiod_feed *f);
/* Fails the reader's waiting and future reads (before a stop or seek of the track it plays,
   so audiod's decoder never waits for a writer that has stopped). */
void audiod_feed_abort(struct audiod_feed *f);
/* True once a read has failed because of an explicit abort. */
bool audiod_feed_read_aborted(struct audiod_feed *f);

/* Reader, audiod: a dec_reader over the feed (blocking read; seek within the kept bytes or
   ahead; size: unbounded). */
void audiod_feed_reader(struct audiod_feed *f, struct dec_reader *out);
/* For the sole reader only. Cumulative microseconds spent blocked in read,
   modulo 2^32, so the decoder can exclude this wait from its load. */
uint32_t audiod_feed_wait_us(const struct audiod_feed *f);
/* A dec_probe for dec_open_known(). */
void audiod_feed_probe(const struct audiod_feed *f, struct dec_probe *out);

#ifdef __cplusplus
}
#endif

#endif
