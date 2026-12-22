/* SPDX-License-Identifier: MIT */
/*
 * RIFF WAVE: PCM 8 (unsigned), 16, 24 and 32-bit integer, IMA ADPCM, A-law and µ-law, mono or
 * stereo. Wider samples are truncated to 16 bits (the top bits kept), as FFmpeg does.
 */
#include "ima_tables.h"
#include <string.h>

#include "internal.h"

enum {
	WAV_PCM = 1,
	WAV_ALAW = 6,
	WAV_MULAW = 7,
	WAV_IMA = 0x11,
	WAV_EXTENSIBLE = 0xFFFE,
};

#define WAV_MAX_CHUNKS 64
#define WAV_MIN_RATE   4000 /* below it, a decode call has no whole frame at the output rate */
#define WAV_IN_BUF     4096
#define WAV_MAX_BLOCK  WAV_IN_BUF
#define WAV_PCM_FRAMES 1024 /* frames per conversion step; a multiple of 8 */

struct ima_ch {
	int32_t pred;
	int32_t index;
};

struct wav {
	struct dec_in in;
	uint16_t tag;
	uint8_t ch;
	uint8_t bits;
	bool native_feed; /* 16-bit PCM in host byte order */
	uint32_t rate;
	uint32_t block_align;
	uint32_t block_frames; /* IMA: frames per block */
	uint64_t data_start, data_end;
	uint64_t frames; /* total */
	uint64_t pos;    /* next frame to deliver */
	/* IMA: the block being decoded stays in in_buf; ima_left frames of it are still to come. */
	struct ima_ch ima[2];
	const uint8_t *ima_ptr;
	uint32_t ima_len, ima_bytes, ima_left;
	struct dec_pcm pcm;
	int16_t pcm_buf[WAV_PCM_FRAMES * 2];
	uint8_t in_buf[WAV_IN_BUF];
};

static int16_t alaw(uint8_t a) {
	int t, seg;

	a ^= 0x55;
	t = (a & 0x0F) << 4;
	seg = (a & 0x70) >> 4;
	if (seg == 0)
		t += 8;
	else
		t = (t + 0x108) << (seg - 1);
	return (int16_t)((a & 0x80) ? t : -t);
}

static int16_t mulaw(uint8_t u) {
	int t;

	u = (uint8_t)~u;
	t = ((u & 0x0F) << 3) + 0x84;
	t <<= (u & 0x70) >> 4;
	return (int16_t)((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

/* The difference is computed as ((2 * delta + 1) * step) >> 3 like FFmpeg (and its encoder),
 * not by the IMA reference's shift-and-add, which rounds each term down: the two differ by a
 * few LSBs. */
static int16_t ima_nibble(struct ima_ch *c, unsigned nib) {
	int32_t diff = ((2 * (int32_t)(nib & 7) + 1) * ima_steps[c->index]) >> 3;

	c->pred += (nib & 8) ? -diff : diff;
	c->pred = dec_sat16(c->pred);
	c->index += ima_index[nib];
	if (c->index < 0)
		c->index = 0;
	else if (c->index > 88)
		c->index = 88;
	return (int16_t)c->pred;
}

/* Starts the IMA ADPCM block (Microsoft layout: a 4-byte header per channel, then 4-byte groups
 * of eight nibbles per channel) of len bytes at b: its first frame goes to out. */
static bool ima_start(struct wav *w, const uint8_t *b, uint32_t len, int16_t *out) {
	for (unsigned k = 0; k < w->ch; k++) {
		w->ima[k].pred = (int16_t)dec_le16(b + 4 * k);
		w->ima[k].index = b[4 * k + 2];
		if (w->ima[k].index > 88)
			return false;
		out[k] = (int16_t)w->ima[k].pred;
	}
	w->ima_len = len;
	w->ima_ptr = b + 4 * w->ch;
	w->ima_bytes = len - 4u * w->ch;
	w->ima_left = (len == w->block_align ? w->block_frames : w->ima_bytes * 2 / w->ch + 1) - 1;
	return true;
}

/* Decodes up to max (a multiple of 8) more frames of the current block into out. */
static uint32_t ima_more(struct wav *w, int16_t *out, uint32_t max) {
	const uint8_t ch = w->ch;
	uint32_t n = 0;

	while (n < max && w->ima_left > 0 && w->ima_bytes >= 4u * ch) {
		uint32_t group = w->ima_left < 8 ? w->ima_left : 8;
		for (unsigned k = 0; k < ch; k++) {
			for (uint32_t i = 0; i < group; i++) {
				unsigned nib = (w->ima_ptr[i / 2] >> ((i & 1) * 4)) & 0xF;
				out[(n + i) * ch + k] = ima_nibble(&w->ima[k], nib);
			}
			w->ima_ptr += 4;
			w->ima_bytes -= 4;
		}
		n += group;
		w->ima_left -= group;
	}
	return n;
}

static int parse(struct wav *w, const struct dec_reader *rd, const struct dec_probe *p) {
	uint8_t h[40];
	uint64_t off = p->audio_start, end = p->size;
	bool have_fmt = false;

	if (!dec_pread(rd, h, 12, off))
		return DEC_ERR_IO;
	if (memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0)
		return DEC_ERR_FORMAT;
	off += 12;
	for (unsigned i = 0; i < WAV_MAX_CHUNKS && off + 8 <= end; i++) {
		if (!dec_pread(rd, h, 8, off))
			return DEC_ERR_IO;
		uint32_t len = dec_le32(h + 4);
		uint64_t body = off + 8;
		if (memcmp(h, "fmt ", 4) == 0) {
			if (len < 16)
				return DEC_ERR_CORRUPT;
			uint32_t n = len < sizeof(h) ? len : (uint32_t)sizeof(h);
			if (!dec_pread(rd, h, n, body))
				return DEC_ERR_IO;
			w->tag = dec_le16(h);
			w->ch = (uint8_t)(dec_le16(h + 2) > 255 ? 255 : dec_le16(h + 2));
			w->rate = dec_le32(h + 4);
			w->block_align = dec_le16(h + 12);
			w->bits = (uint8_t)(dec_le16(h + 14) > 255 ? 255 : dec_le16(h + 14));
			if (w->tag == WAV_EXTENSIBLE) {
				if (n < 40)
					return DEC_ERR_CORRUPT;
				w->tag = dec_le16(h + 24);
			}
			if (w->tag == WAV_IMA) {
				if (n < 20)
					return DEC_ERR_CORRUPT;
				w->block_frames = dec_le16(h + 18);
			}
			have_fmt = true;
		} else if (memcmp(h, "data", 4) == 0) {
			if (!have_fmt)
				return DEC_ERR_CORRUPT;
			w->data_start = body;
			/* Streaming writers leave 0 or 0xFFFFFFFF; the data then runs to the end. */
			w->data_end = (len == 0 || len == 0xFFFFFFFFu || body + len > end) ? end : body + len;
			return DEC_OK;
		}
		off = body + len + (len & 1);
	}
	return DEC_ERR_CORRUPT;
}

static int wav_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct wav *w = state;
	int r = parse(w, rd, p);
	uint64_t bytes;

	if (r != DEC_OK)
		return r;
	if (w->ch < 1 || w->ch > 2 || w->rate < WAV_MIN_RATE || w->rate > 192000)
		return DEC_ERR_UNSUPPORTED;
	switch (w->tag) {
		case WAV_PCM:
			if (w->bits != 8 && w->bits != 16 && w->bits != 24 && w->bits != 32)
				return DEC_ERR_UNSUPPORTED;
			w->block_align = (uint32_t)w->ch * (w->bits / 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
			w->native_feed = p->feed && w->bits == 16;
#endif
			break;
		case WAV_ALAW:
		case WAV_MULAW:
			if (w->bits != 8)
				return DEC_ERR_UNSUPPORTED;
			w->block_align = w->ch;
			break;
		case WAV_IMA:
			if (w->bits != 4 || w->block_align <= 4u * w->ch || w->block_align > WAV_MAX_BLOCK)
				return DEC_ERR_UNSUPPORTED;
			/* The block size decides the frame count; a header that disagrees is ignored. */
			w->block_frames = (w->block_align - 4u * w->ch) * 2 / w->ch + 1;
			break;
		default:
			return DEC_ERR_UNSUPPORTED;
	}
	bytes = w->data_end - w->data_start;
	if (w->tag == WAV_IMA) {
		uint64_t blocks = bytes / w->block_align;
		w->frames = blocks * w->block_frames;
		/* A short last block still holds its header and some nibble groups. */
		uint64_t rest = bytes % w->block_align;
		if (rest > 4u * w->ch)
			w->frames += (rest - 4u * w->ch) * 2 / w->ch + 1;
	} else {
		w->frames = bytes / w->block_align;
	}
	din_init(&w->in, rd, w->in_buf, sizeof(w->in_buf), w->data_start, w->data_end);
	w->pcm.buf = w->pcm_buf;
	w->pcm.ch = w->ch;
	return DEC_OK;
}

static void wav_info(void *state, struct dec_info *out) {
	struct wav *w = state;

	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_WAV;
	out->channels = w->ch;
	out->sample_rate = w->rate;
	out->frames = w->frames;
	out->duration_ms = (uint32_t)(w->frames * 1000 / w->rate);
	out->bitrate = (uint32_t)((uint64_t)w->block_align * 8 * w->rate /
	                          (w->tag == WAV_IMA ? w->block_frames : 1));
	out->seekable = true;
}

/* Converts the next chunk of frames into pcm_buf. */
static long fill(struct wav *w) {
	int16_t *o = w->pcm_buf;
	uint32_t n;

	w->pcm.len = w->pcm.pos = 0;
	if (w->tag == WAV_IMA) {
		n = 0;
		if (w->ima_left == 0) {
			if (w->ima_ptr)
				din_skip(&w->in, w->ima_len);
			w->ima_ptr = NULL;
			uint32_t got = din_need(&w->in, w->block_align);
			if (got <= 4u * w->ch)
				return w->in.error ? DEC_ERR_IO : 0;
			if (!ima_start(w, din_ptr(&w->in), got, o))
				return DEC_ERR_CORRUPT;
			n = 1;
		}
		n += ima_more(w, o + n * w->ch, WAV_PCM_FRAMES - 8);
		w->pcm.len = n;
		return (long)n;
	}
	uint32_t want = WAV_PCM_FRAMES * w->block_align;
	if (want > w->in.cap)
		want = w->in.cap / w->block_align * w->block_align;
	uint32_t got = din_need(&w->in, want);
	n = got / w->block_align;
	if (n == 0)
		return w->in.error ? DEC_ERR_IO : 0;
	const uint8_t *b = din_ptr(&w->in);
	uint32_t samples = n * w->ch;
	switch (w->tag) {
		case WAV_ALAW:
			for (uint32_t i = 0; i < samples; i++)
				o[i] = alaw(b[i]);
			break;
		case WAV_MULAW:
			for (uint32_t i = 0; i < samples; i++)
				o[i] = mulaw(b[i]);
			break;
		default:
			switch (w->bits) {
				case 8:
					for (uint32_t i = 0; i < samples; i++)
						o[i] = (int16_t)((b[i] - 128) * 256);
					break;
				case 16:
					for (uint32_t i = 0; i < samples; i++)
						o[i] = (int16_t)dec_le16(b + 2 * i);
					break;
				case 24:
					for (uint32_t i = 0; i < samples; i++)
						o[i] = (int16_t)dec_le16(b + 3 * i + 1);
					break;
				default:
					for (uint32_t i = 0; i < samples; i++)
						o[i] = (int16_t)dec_le16(b + 4 * i + 2);
					break;
			}
	}
	din_skip(&w->in, (uint64_t)n * w->block_align);
	w->pcm.len = n;
	return n;
}

/* Interleaved signed 16-bit PCM already has the output representation.
   Keep reads within the 8 KiB feed lookahead even on larger requests. */
static long read_native_feed(struct wav *w, int16_t *pcm, size_t max) {
	if (max > 2048)
		max = 2048;
	if (max > w->frames - w->pos)
		max = (size_t)(w->frames - w->pos);
	if (!max)
		return 0;
	uint64_t off = w->data_start + w->pos * w->block_align;
	ssize_t got = dec_pread_some(w->in.rd, pcm, max * w->block_align, off);
	if (got < 0)
		return DEC_ERR_IO;
	uint32_t n = (uint32_t)got / w->block_align;
	w->pos += n;
	return n;
}

static long wav_decode(void *state, int16_t *pcm, size_t max) {
	struct wav *w = state;
	size_t done = 0;

	if (w->native_feed)
		return read_native_feed(w, pcm, max);
	while (done < max) {
		size_t k = dec_pcm_take(&w->pcm, pcm + done * w->ch, max - done);
		done += k;
		if (done == max)
			break;
		long r = fill(w);
		if (r < 0)
			return done ? (long)done : r;
		if (r == 0)
			break;
	}
	w->pos += done;
	return (long)done;
}

static long wav_seek(void *state, uint32_t ms) {
	struct wav *w = state;
	uint64_t frame = (uint64_t)ms * w->rate / 1000;

	if (frame > w->frames)
		frame = w->frames;
	w->pcm.len = w->pcm.pos = 0;
	w->pcm.skip = 0;
	if (w->tag == WAV_IMA) {
		uint64_t block = frame / w->block_frames;
		w->ima_ptr = NULL;
		w->ima_left = 0;
		din_seek(&w->in, w->data_start + block * w->block_align);
		w->pcm.skip = (uint32_t)(frame - block * w->block_frames);
	} else {
		din_seek(&w->in, w->data_start + frame * w->block_align);
	}
	w->pos = frame;
	return (long)(frame * 1000 / w->rate);
}

static void wav_close(void *state) {
	(void)state;
}

const struct dec_backend dec_backend_wav = {
        .name = "wav",
        .format = TAGS_FMT_WAV,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct wav),
        .open = wav_open,
        .info = wav_info,
        .decode = wav_decode,
        .seek = wav_seek,
        .close = wav_close,
};
