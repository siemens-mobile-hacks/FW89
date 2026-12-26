/* SPDX-License-Identifier: MIT */
/*
 * Native FLAC with the subframes decoded by a frame decoder, FW89's DSP code on the phone
 * (audiod/flac_dsp.h). This file does the framing: STREAMINFO, finding each frame (sync code,
 * header CRC-8, then the next frame's header and this frame's CRC-16 to find where it ends),
 * and seeking by bisection over the frame headers' sample numbers. Frames that fail the
 * CRC-16 are skipped, as dr_flac skips them; frames the frame decoder refuses go to dr_flac.
 */
#include <stdlib.h>
#include <string.h>

#include "audiod/flac_dsp.h"
#include "arm_codecs.h"
#include "internal.h"

/* A verbatim 4608-sample frame of a 16-bit stereo side channel is 19,008 bytes after a header
 * of at most 16; the next frame's header must be in the buffer as well. */
#define FD_IN_CAP      DEC_FLAC_DSP_INPUT
#define FD_HEADER_MAX  (FD_IN_CAP - DEC_FLAC_DSP_MAX_FRAME)
#define FD_SEEK_LINEAR (64u * 1024)

struct fd_header {
	uint64_t sample; /* first sample of the frame */
	uint32_t block;
	uint8_t len; /* header bytes, CRC-8 included */
	uint8_t assignment;
};

struct flacdsp {
	const struct dec_reader *rd;
	uint64_t first; /* offset of the first frame */
	uint64_t end;
	bool feed, packet_end;
	dec_drflac *arm; /* held once a frame needed it */
	uint8_t streaminfo[34];
	uint32_t rate;
	uint8_t ch, bps;
	uint16_t max_block;
	uint32_t max_frame; /* bytes; bounds the search for a frame's end */
	uint64_t total; /* samples, 0 when unknown */
	uint32_t bitrate;
	struct dec_in in;
	struct dec_pcm pcm;
	dec_direct_sink sink;
	void *sink_ctx;
	union {
		int16_t pcm_buf[DEC_FLAC_DSP_MAX_BLOCK * 2];
		uint16_t job[4 + (DEC_FLAC_DSP_MAX_FRAME + 1) / 2];
	};
	uint8_t in_buf[FD_IN_CAP];
};

static struct dec_flac_dsp_ops ops;
static struct dec_flac_dsp_stats stats;

void dec_flac_dsp_init(const struct dec_flac_dsp_ops *o) {
	if (o)
		ops = *o;
	else
		memset(&ops, 0, sizeof(ops));
}

void dec_flac_dsp_stats(struct dec_flac_dsp_stats *out, bool reset) {
	*out = stats;
	if (reset)
		memset(&stats, 0, sizeof(stats));
}

static uint8_t crc8(const uint8_t *p, size_t n) {
	uint8_t c = 0;

	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x07 : c << 1);
	}
	return c;
}

static uint16_t crc16_table[256];

static void crc16_init(void) {
	if (crc16_table[1])
		return;
	for (unsigned i = 0; i < 256; i++) {
		uint16_t c = (uint16_t)(i << 8);
		for (int b = 0; b < 8; b++)
			c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x8005 : c << 1);
		crc16_table[i] = c;
	}
}

static uint16_t crc16(uint16_t c, const uint8_t *p, size_t n) {
	while (n--)
		c = (uint16_t)(c << 8 ^ crc16_table[(c >> 8) ^ *p++]);
	return c;
}

/* The frame header at b (RFC 9639 9.1), checked against the stream: false when it isn't one. */
static bool parse_header(const struct flacdsp *s, const uint8_t *b, size_t n, struct fd_header *h) {
	static const uint32_t rates[12] = {
	        0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
	static const uint8_t depths[8] = {0, 8, 12, 0, 16, 20, 24, 32};
	size_t i = 4;

	if (n < 6 || b[0] != 0xFF || (b[1] & 0xFE) != 0xF8 || (b[3] & 1))
		return false;
	unsigned bs = b[2] >> 4, rc = b[2] & 15, ca = b[3] >> 4, sz = (b[3] >> 1) & 7;
	if (bs == 0 || rc == 15 || ca > 10 || (ca < 8 ? ca + 1u : 2u) != s->ch)
		return false;
	if (sz != 0 && depths[sz] != s->bps)
		return false;
	/* The coded number: UTF-8 style, up to 7 bytes. */
	unsigned extra = 0;
	uint64_t num = b[i];
	if (b[i] >= 0x80) {
		if (b[i] < 0xC0 || b[i] == 0xFF)
			return false;
		while (b[i] & (0x80 >> (extra + 1)))
			extra++;
		num = b[i] & (0x3F >> extra);
		if (i + 1 + extra > n)
			return false;
		for (unsigned k = 1; k <= extra; k++) {
			if ((b[i + k] & 0xC0) != 0x80)
				return false;
			num = num << 6 | (b[i + k] & 0x3F);
		}
	}
	i += 1 + extra;
	if (i + 5 > n)
		return false;
	if (bs == 6)
		h->block = b[i++] + 1u;
	else if (bs == 7) {
		h->block = (uint32_t)(b[i] << 8 | b[i + 1]) + 1u;
		i += 2;
	} else if (bs == 1)
		h->block = 192;
	else if (bs <= 5)
		h->block = 576u << (bs - 2);
	else
		h->block = 256u << (bs - 8);
	uint32_t rate = rc < 12 ? rates[rc] : 0;
	if (rc == 12)
		rate = b[i++] * 1000u;
	else if (rc >= 13) {
		rate = (uint32_t)(b[i] << 8 | b[i + 1]) * (rc == 14 ? 10u : 1u);
		i += 2;
	}
	if ((rc != 0 && rate != s->rate) || h->block > s->max_block)
		return false;
	if (crc8(b, i) != b[i])
		return false;
	h->len = (uint8_t)(i + 1);
	h->assignment = (uint8_t)ca;
	/* Fixed block size: the number counts frames of the stream's block size. */
	h->sample = (b[1] & 1) ? num : num * s->max_block;
	return true;
}

/* A FLAC feed appends complete frames atomically. Read available packets
 * once, without waiting for 20 KiB (minutes of compressed silence). Only
 * a full read can split a packet. Retain its tail for the next refill. */
static uint32_t feed_frames(struct flacdsp *s) {
	struct dec_in *in = &s->in;
	uint32_t keep = in->len - in->pos;
	if (keep && s->packet_end)
		return keep;
	if (keep)
		memmove(in->buf, din_ptr(in), keep);
	in->base += in->pos;
	in->pos = 0;
	in->len = keep;
	ssize_t n = in->rd->read(in->rd->ctx, in->buf + keep, in->cap - keep);
	if (n < 0) {
		in->error = true;
		return 0;
	}
	in->len += (uint32_t)n;
	s->packet_end = in->len < in->cap;
	return in->len;
}

/*
 * Finds the next frame from the input position, skipping what isn't one. A frame ends where a
 * header follows (or the stream ends) and the CRC-16 of what comes before matches. Returns 1 with
 * the frame at din_ptr() (the input moved to it), 0 at the end, DEC_ERR_IO.
 */
static int next_frame(struct flacdsp *s, struct fd_header *h, uint32_t *len) {
	for (;;) {
		uint32_t avail = s->feed ? feed_frames(s) : din_need(&s->in, FD_IN_CAP);
		if (s->in.error)
			return DEC_ERR_IO;
		bool to_end = s->feed ? s->packet_end : din_tell(&s->in) + avail >= s->end;
		if (avail < FD_HEADER_MAX && !to_end)
			return DEC_ERR_IO;
		const uint8_t *p = din_ptr(&s->in);
		if (avail < 6)
			return 0;
		if (!parse_header(s, p, avail, h)) {
			const uint8_t *ff = memchr(p + 1, 0xFF, avail - 1);
			din_skip(&s->in, ff ? (uint64_t)(ff - p) : avail);
			continue;
		}
		uint16_t crc = crc16(0, p, h->len);
		uint32_t done = h->len, q = h->len + 1u;
		uint32_t limit = avail < s->max_frame + 1 ? avail : s->max_frame + 1;
		struct fd_header nh;
		for (;;) {
			const uint8_t *ff = q < limit ? memchr(p + q, 0xFF, limit - q) : NULL;
			if (!ff) {
				q = limit;
				break;
			}
			q = (uint32_t)(ff - p);
			if (q >= done + 2 && parse_header(s, ff, avail - q, &nh)) {
				crc = crc16(crc, p + done, q - 2 - done);
				done = q - 2;
				if (crc == dec_be16(p + q - 2)) {
					*len = q;
					return 1;
				}
			}
			q++;
		}
		/* Last frame of the stream or the last complete packet in a feed. */
		if (to_end && avail >= done + 2 && avail <= s->max_frame) {
			crc = crc16(crc, p + done, avail - 2 - done);
			if (crc == dec_be16(p + avail - 2)) {
				*len = avail;
				return 1;
			}
		}
		din_skip(&s->in, 1);
	}
}

static int fd_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct flacdsp *s = state;
	uint8_t h[4];

	if (!ops.frame)
		return DEC_ERR_UNSUPPORTED;
	s->rd = rd;
	s->feed = p->feed;
	s->end = p->audio_end > p->audio_start ? p->audio_end : p->size;
	uint64_t off = p->audio_start;
	if (!dec_pread(rd, h, 4, off) || memcmp(h, "fLaC", 4) != 0)
		return DEC_ERR_FORMAT;
	off += 4;
	bool last = false, have_info = false;
	/* Match the metadata walk limit in lib/tags. */
	for (unsigned blocks = 0; !last; blocks++) {
		if (blocks >= 256 || !dec_pread(rd, h, 4, off))
			return DEC_ERR_CORRUPT;
		last = h[0] & 0x80;
		uint32_t blen = (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
		if ((h[0] & 0x7F) == 0) {
			if (blen != 34 || !dec_pread(rd, s->streaminfo, 34, off + 4))
				return DEC_ERR_CORRUPT;
			have_info = true;
		}
		off += 4 + (uint64_t)blen;
		if (off > s->end)
			return DEC_ERR_CORRUPT;
	}
	if (!have_info)
		return DEC_ERR_CORRUPT;
	const uint8_t *si = s->streaminfo;
	unsigned min_block = dec_be16(si), max_block = dec_be16(si + 2);
	uint32_t max_frame = (uint32_t)si[7] << 16 | (uint32_t)si[8] << 8 | si[9];
	s->rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
	s->ch = (uint8_t)(((si[12] >> 1) & 7) + 1);
	s->bps = (uint8_t)((((si[12] & 1) << 4) | si[13] >> 4) + 1);
	s->total = (uint64_t)(si[13] & 15) << 32 | dec_be32(si + 14);
	if (s->rate == 0 || min_block < 16 || max_block < min_block)
		return DEC_ERR_CORRUPT;
	/* A frame and the next one's header must fit the input buffer. */
	if (max_block > DEC_FLAC_DSP_MAX_BLOCK || s->ch > 2 || s->bps > DEC_FLAC_DSP_MAX_BPS ||
	        s->bps < 4 || max_frame > DEC_FLAC_DSP_MAX_FRAME)
		return DEC_ERR_UNSUPPORTED;
	s->max_block = (uint16_t)max_block;
	/* Unknown (0): a verbatim frame's, the largest there is. */
	s->max_frame = max_frame ? max_frame
	                         : 18u + s->ch * (2u + (max_block * (s->bps + 1u) + 7u) / 8u);
	s->first = off;
	if (s->feed && rd->seek(rd->ctx, off) != 0)
		return DEC_ERR_IO;
	if (s->total && !s->feed)
		s->bitrate = (uint32_t)((p->audio_end - p->audio_start) * 8 * s->rate / s->total);
	crc16_init();
	din_init(&s->in, rd, s->in_buf, FD_IN_CAP, s->first, s->end);
	s->pcm.buf = s->pcm_buf;
	s->pcm.ch = s->ch;
	return DEC_OK;
}

static void fd_info(void *state, struct dec_info *out) {
	struct flacdsp *s = state;

	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_FLAC;
	out->channels = s->ch;
	out->sample_rate = s->rate;
	out->frames = s->total;
	out->duration_ms = (uint32_t)(s->total * 1000 / s->rate);
	out->bitrate = s->bitrate;
	out->seekable = !s->feed && s->total != 0;
}

/* dr_flac on one frame: STREAMINFO and the frame make a stream of their own. */
static long arm_frame(struct flacdsp *s, const uint8_t *frame, uint32_t len, uint32_t block) {
	size_t n = 8 + 34 + (size_t)len;
	uint8_t *buf = malloc(n);
	long got = DEC_ERR_NOMEM;

	if (!buf)
		return got;
	memcpy(buf, "fLaC\x80\x00\x00\x22", 8);
	memcpy(buf + 8, s->streaminfo, 34);
	memcpy(buf + 42, frame, len);
	got = s->arm || dec_drflac_open(&s->arm) == DEC_OK ? s->arm(buf, n, block, s->pcm_buf)
	                                                    : DEC_ERR_CORRUPT;
	free(buf);
	return got;
}

static long decode_frame(struct flacdsp *s, const struct fd_header *h, uint32_t len) {
	struct dec_flac_frame f = {
	        .data = din_ptr(&s->in),
	        .len = len,
	        .header_len = h->len,
	        .blocksize = (uint16_t)h->block,
	        .assignment = h->assignment,
	        .channels = s->ch,
	        .bps = s->bps,
	};
	long r = ops.frame ? ops.frame(ops.ctx, &f, s->pcm_buf) : DEC_ERR_UNSUPPORTED;

	if (r == (long)h->block) {
		stats.dsp_frames++;
		return r;
	}
	stats.arm_frames++;
	return arm_frame(s, f.data, len, h->block);
}

static int fd_direct(void *state, dec_direct_sink sink, void *ctx) {
	struct flacdsp *s = state;
	if (s->feed)
		return DEC_ERR_UNSUPPORTED;
	s->sink = sink;
	s->sink_ctx = ctx;
	return DEC_OK;
}

/* One complete compressed frame per queue entry. The cursor can report
 * its duration across several decoder calls. Output waits for all of it. */
static void queue_frame(struct flacdsp *s, const struct fd_header *h, uint32_t len) {
	unsigned skip = s->pcm.skip < h->block ? s->pcm.skip : h->block;
	if (skip == h->block)
		return;
	s->job[0] = len;
	s->job[1] = h->len;
	s->job[2] = h->block;
	s->job[3] = h->assignment | (s->ch << 4) | (s->bps << 8);
	s->job[4 + (len - 1) / 2] = 0;
	memcpy(s->job + 4, din_ptr(&s->in), len);
	const struct dec_direct_granule g = {
	        .codec = DEC_DIRECT_FLAC, .job = s->job, .words = 4 + (len + 1) / 2,
	        .head = skip, .frames = h->block - skip,
	};
	s->sink(s->sink_ctx, &g);
}

static long fd_decode(void *state, int16_t *pcm, size_t max) {
	struct flacdsp *s = state;
	size_t done = 0;

	while (done < max) {
		size_t n = dec_pcm_take(&s->pcm, s->sink ? NULL : pcm + done * s->ch, max - done);
		if (n) {
			done += n;
			if (s->sink)
				break;
			continue;
		}
		struct fd_header h;
		uint32_t len;
		int r = next_frame(s, &h, &len);
		if (r < 0)
			return done ? (long)done : r;
		if (r == 0)
			break;
		if (s->sink) {
			queue_frame(s, &h, len);
			din_skip(&s->in, len);
			s->pcm.len = h.block;
			s->pcm.pos = 0;
			continue;
		}
		long got = decode_frame(s, &h, len);
		din_skip(&s->in, len);
		if (got < 0)
			continue; /* dr_flac couldn't either: skipped like a CRC mismatch */
		s->pcm.len = (uint32_t)got;
		s->pcm.pos = 0;
	}
	return (long)done;
}

/* The first header at or after off (CRC-8 checked only): its offset, or UINT64_MAX. */
static uint64_t header_from(struct flacdsp *s, uint64_t off, struct fd_header *h) {
	din_seek(&s->in, off);
	for (uint64_t scanned = 0; scanned < FD_SEEK_LINEAR;) {
		uint32_t avail = din_need(&s->in, FD_IN_CAP);
		if (avail < FD_HEADER_MAX)
			return UINT64_MAX;
		const uint8_t *p = din_ptr(&s->in);
		for (uint32_t i = 0; i + FD_HEADER_MAX <= avail; i++) {
			if (p[i] == 0xFF && parse_header(s, p + i, avail - i, h))
				return din_tell(&s->in) + i;
		}
		din_skip(&s->in, avail - FD_HEADER_MAX + 1);
		scanned += avail - FD_HEADER_MAX + 1;
	}
	return UINT64_MAX;
}

static long fd_seek(void *state, uint32_t ms) {
	struct flacdsp *s = state;
	uint64_t target = (uint64_t)ms * s->rate / 1000;
	uint64_t lo = s->first, hi = s->end;
	struct fd_header h;
	uint32_t len;

	if (s->total && target > s->total)
		target = s->total;
	while (hi - lo > FD_SEEK_LINEAR) {
		uint64_t mid = lo + (hi - lo) / 2, at = header_from(s, mid, &h);
		if (s->in.error)
			return DEC_ERR_IO;
		if (at < hi && h.sample <= target)
			lo = at;
		else
			hi = mid;
	}
	din_seek(&s->in, lo);
	for (;;) {
		int r = next_frame(s, &h, &len);
		if (r < 0)
			return r;
		if (r == 0 || h.sample + h.block > target)
			break;
		din_skip(&s->in, len);
	}
	s->pcm.len = s->pcm.pos = 0;
	s->pcm.skip = 0;
	if (din_tell(&s->in) < s->end && h.sample <= target)
		s->pcm.skip = (uint32_t)(target - h.sample);
	s->pcm.done = target;
	return (long)(target * 1000 / s->rate);
}

static void fd_close(void *state) {
	if (((struct flacdsp *)state)->arm)
		dec_drflac_close();
}

const struct dec_backend dec_backend_flac_dsp = {
        .name = "flac-dsp",
        .format = TAGS_FMT_FLAC,
        .rank = DEC_RANK_DSP,
        .state_size = sizeof(struct flacdsp),
        .open = fd_open,
        .info = fd_info,
        .decode = fd_decode,
        .seek = fd_seek,
        .close = fd_close,
        .direct = fd_direct,
};
