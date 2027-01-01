/* SPDX-License-Identifier: MIT */
/*
 * MPEG-1/2/2.5 layer III through Helix or pvmp3; mp3-dsp is Helix with the synthesis on the
 * DSP (mp3_helix_dsp.c, doc/mp3-dsp.md). FW89 does the framing: frame sync,
 * skipping ID3v2 (from lib/tags' audio_start), the Xing/Info and VBRI header frames for
 * duration and seeking, and the LAME tag's encoder delay and padding for gapless output
 * (trimmed the way FFmpeg trims them).
 *
 * Seeking is exact inside the part of the file already read (seek index) or within a short
 * forward scan; beyond that it is computed for CBR files and estimated from the Xing table of
 * contents or the average byte rate for VBR files. The decoder starts a few frames early
 * (pre-roll) so that the bit reservoir and the filterbank overlap are filled again.
 */
#include <stdlib.h>
#include <string.h>

#include "arm_codecs.h"
#include "internal.h"
#include "audiod/mp3_dsp.h"

#define MP3_IN_BUF        4096
#define MP3_MAX_FRAME     2881 /* MPEG-2.5 layer III at 160 kbit/s and 8 kHz, with padding */
#define MP3_SYNC_SEARCH   (64u * 1024)
#define MP3_DECODER_DELAY 529 /* samples; what FFmpeg skips on top of the LAME tag's delay */

#ifdef FW89_HELIX
#include "audiod/helix.h"
#include "mp3_helix_dsp.h"
#include <libhelix-mp3/mp3dec.h>
#endif

struct mp3 {
#ifdef FW89_HELIX
	bool helix;
	struct mp3_dsp *dsp;
	bool direct;
	unsigned mono_rate; /* mono for an output of this rate (mp3_mono()), or 0 */
	uint8_t stream_ch;  /* ch without it */
#endif
	void *mem;
	const struct dec_pvmp3 *pv; /* held */
	tPVMP3DecoderExternal ext;
	struct dec_in in;
	uint64_t first;  /* offset of the first audio frame */
	uint64_t end;    /* end of the audio */
	uint64_t frame;  /* number of the next frame to read (0 = first audio frame) */
	uint8_t version; /* of the first frame: frames must agree with it */
	uint8_t ch;      /* output channels */
	uint32_t rate;
	uint32_t spf;     /* samples per frame */
	uint32_t bitrate; /* first frame's, kbit/s */
	bool cbr;
	uint32_t xing_frames; /* audio frames from Xing/VBRI, or 0 */
	uint64_t xing_bytes;
	bool has_toc;
	uint8_t toc[100];
	uint32_t start_skip; /* samples dropped at the start (gapless) */
	uint64_t total;      /* samples to deliver, 0 when unknown */
	uint32_t duration_ms;
	uint32_t avg_bitrate;
	struct dec_seekidx idx;
	struct dec_pcm pcm;
	int16_t pcm_buf[1152 * 2];
	uint8_t frame_buf[MP3_MAX_FRAME];
	uint8_t in_buf[MP3_IN_BUF];
};

static bool same_stream(const struct mp3 *s, const struct tags_mpeg_frame *f) {
	return f->layer == 3 && f->version == s->version && f->sample_rate == s->rate;
}

/* Finds the next frame at or after the current position whose successor also parses (unless
 * the audio ends first). Leaves the input at the frame and fills *f. */
static bool sync(struct mp3 *s, struct tags_mpeg_frame *f, bool first, uint32_t limit) {
	uint64_t start = din_tell(&s->in);

	while (din_tell(&s->in) - start < limit) {
		if (din_need(&s->in, 4) < 4)
			return false;
		const uint8_t *b = din_ptr(&s->in);
		if (b[0] == 0xFF && tags_mpeg_frame(b, f) && (first ? f->layer == 3 : same_stream(s, f))) {
			uint64_t at = din_tell(&s->in);
			uint8_t nb[4];
			struct tags_mpeg_frame g;
			if (at + f->frame_len + 4 > s->end)
				return true;
			if (dec_pread(s->in.rd, nb, 4, at + f->frame_len) && tags_mpeg_frame(nb, &g) &&
			        g.layer == f->layer && g.version == f->version &&
			        g.sample_rate == f->sample_rate) {
				din_seek(&s->in, at);
				return true;
			}
			din_seek(&s->in, at);
		}
		din_skip(&s->in, 1);
	}
	return false;
}

/* Xing/Info (with the LAME tag) or VBRI in the frame at the current position. True when the
 * frame is such a header frame, which carries no audio. */
static bool parse_vbr_header(struct mp3 *s, const struct tags_mpeg_frame *f) {
	uint32_t len = f->frame_len;
	const uint8_t *b;
	unsigned side = f->version == 1 ? (f->channels == 1 ? 17 : 32) : (f->channels == 1 ? 9 : 17);

	if (din_need(&s->in, len) < len)
		return false;
	b = din_ptr(&s->in);
	uint32_t x = 4 + side;
	if (x + 8 <= len && (memcmp(b + x, "Xing", 4) == 0 || memcmp(b + x, "Info", 4) == 0)) {
		uint32_t flags = dec_be32(b + x + 4);
		uint32_t p = x + 8;
		s->cbr = memcmp(b + x, "Info", 4) == 0;
		if ((flags & 1) && p + 4 <= len) {
			s->xing_frames = dec_be32(b + p);
			p += 4;
		}
		if ((flags & 2) && p + 4 <= len) {
			s->xing_bytes = dec_be32(b + p);
			p += 4;
		}
		if ((flags & 4) && p + 100 <= len) {
			memcpy(s->toc, b + p, 100);
			s->has_toc = true;
			p += 100;
		}
		if (flags & 8)
			p += 4;
		if (p + 24 <= len && (memcmp(b + p, "LAME", 4) == 0 || memcmp(b + p, "Lavf", 4) == 0 ||
		                             memcmp(b + p, "Lavc", 4) == 0)) {
			uint32_t delay = (uint32_t)b[p + 21] << 4 | b[p + 22] >> 4;
			uint32_t pad = (uint32_t)(b[p + 22] & 0xF) << 8 | b[p + 23];
			s->start_skip = delay + MP3_DECODER_DELAY;
			if (s->xing_frames) {
				uint64_t all = (uint64_t)s->xing_frames * s->spf;
				uint64_t cut = (uint64_t)delay + pad;
				s->total = all > cut ? all - cut : 0;
			}
		}
		return true;
	}
	if (36 + 18 <= len && memcmp(b + 36, "VBRI", 4) == 0) {
		s->xing_bytes = dec_be32(b + 36 + 10);
		s->xing_frames = dec_be32(b + 36 + 14);
		return true;
	}
	return false;
}

#ifdef FW89_HELIX
/* One synthesis for both channels, of the subbands (rate / 64 Hz each) the output carries. */
static void helix_limit(struct mp3 *s) {
	MP3SetDownmix(s->mem, s->mono_rate != 0);
	MP3SetMaxBands(s->mem, (int)((32u * s->mono_rate + s->rate - 1) / s->rate));
}

/* A new decoder, or a copy of from; NULL without memory. */
static void *helix_new(void *from) {
	helix_fast_begin();
	void *mem = from ? MP3CopyDecoder(from) : MP3InitDecoder();
	helix_fast_end();
	return mem;
}
#endif

static int mp3_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct mp3 *s = state;
	struct tags_mpeg_frame f;

	s->end = p->audio_end;
	din_init(&s->in, rd, s->in_buf, sizeof(s->in_buf), p->audio_start, p->audio_end);
	if (!sync(s, &f, true, MP3_SYNC_SEARCH))
		return s->in.error ? DEC_ERR_IO : DEC_ERR_FORMAT;
	if (f.layer != 3)
		return DEC_ERR_UNSUPPORTED;
#ifdef FW89_HELIX
	/* The pinned Helix build requires a 12-bit sync word (MPEG-1 and MPEG-2). */
	if (s->helix && f.version == 25)
		return DEC_ERR_UNSUPPORTED;
#endif
	s->version = f.version;
	s->rate = f.sample_rate;
	s->ch = f.channels;
	s->spf = f.samples;
	s->bitrate = f.bitrate;
	if (parse_vbr_header(s, &f)) {
		din_skip(&s->in, f.frame_len);
		if (!sync(s, &f, false, MP3_SYNC_SEARCH))
			return s->in.error ? DEC_ERR_IO : DEC_ERR_FORMAT;
		s->ch = f.channels;
		s->bitrate = f.bitrate;
	} else {
		s->cbr = true;
	}
	s->first = din_tell(&s->in);
	if (!p->feed && s->cbr && s->xing_frames == 0 && s->bitrate) {
		/* No header frame: assume CBR from the first frame. */
		s->xing_frames = (uint32_t)((s->end - s->first) * 8 * s->rate /
		                            ((uint64_t)s->bitrate * 1000 * s->spf));
	}
	uint64_t samples = s->total ? s->total : (uint64_t)s->xing_frames * s->spf;
	s->duration_ms = (uint32_t)(samples * 1000 / s->rate);
	if (!p->feed && s->duration_ms)
		s->avg_bitrate = (uint32_t)((s->end - s->first) * 8000 / s->duration_ms);
	else
		s->avg_bitrate = s->bitrate * 1000;

#ifdef FW89_HELIX
	if (s->helix) {
		s->mem = helix_new(NULL);
		if (!s->mem)
			return DEC_ERR_NOMEM;
		if (s->dsp)
			mp3_dsp_attach(s->dsp, s->mem);
	} else
#endif
	{
		int r = dec_pvmp3_open(&s->pv);
		if (r != DEC_OK)
			return r;
		s->mem = malloc(s->pv->memory());
		if (!s->mem) {
			dec_pvmp3_close();
			return DEC_ERR_NOMEM;
		}
		memset(&s->ext, 0, sizeof(s->ext));
		s->ext.equalizerType = flat;
		s->ext.crcEnabled = 0;
		s->pv->init(&s->ext, s->mem);
	}
	dec_seekidx_init(&s->idx, 38);
	s->pcm.buf = s->pcm_buf;
	s->pcm.ch = s->ch;
	s->pcm.skip = s->start_skip;
	s->pcm.total = s->total;
	return DEC_OK;
}

static void mp3_info(void *state, struct dec_info *out) {
	struct mp3 *s = state;

	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_MP3;
	out->channels = s->ch;
	out->sample_rate = s->rate;
	out->duration_ms = s->duration_ms;
	out->bitrate = s->avg_bitrate;
	out->frames = s->total;
	out->seekable = s->duration_ms != 0;
}

/* Decodes the frame at the current position into pcm_buf. 1, 0 at the end, or DEC_ERR_*. */
static long next_frame(struct mp3 *s) {
	struct tags_mpeg_frame f;

	if (din_need(&s->in, 4) < 4)
		return s->in.error ? DEC_ERR_IO : 0;
	if (!tags_mpeg_frame(din_ptr(&s->in), &f) || !same_stream(s, &f)) {
		if (!sync(s, &f, false, MP3_SYNC_SEARCH))
			return s->in.error ? DEC_ERR_IO : 0;
	}
	if (f.frame_len > sizeof(s->frame_buf))
		return DEC_ERR_CORRUPT;
	dec_seekidx_add(&s->idx, s->frame, din_tell(&s->in));
	uint32_t got = din_need(&s->in, f.frame_len);
	if (got < f.frame_len)
		return s->in.error ? DEC_ERR_IO : 0; /* a truncated last frame is dropped */
	memcpy(s->frame_buf, din_ptr(&s->in), f.frame_len);
	din_skip(&s->in, f.frame_len);
	s->frame++;

	uint32_t n = f.samples;
	int channels;
	bool ok;
#ifdef FW89_HELIX
	if (s->helix) {
		/* Opened while the track before still had the fast memory (a gapless queue). */
		if (!s->dsp && !helix_is_fast(s->mem) && helix_fast_free()) {
			void *moved = helix_new(s->mem);
			if (moved) {
				MP3FreeDecoder(s->mem);
				s->mem = moved;
			}
		}
		unsigned char *data = s->frame_buf;
		int left = (int)f.frame_len;
		if (s->dsp) {
			uint32_t front = s->pcm.skip < n ? s->pcm.skip : n, keep = n - front;
			if (s->pcm.total) {
				uint64_t rest = s->pcm.total > s->pcm.done ? s->pcm.total - s->pcm.done : 0;
				keep = rest < keep ? (uint32_t)rest : keep;
			}
			mp3_dsp_frame(s->dsp, s->pcm_buf, front, keep, s->ch);
		}
		int rc = MP3Decode(s->mem, &data, &left, s->pcm_buf, 0);
		MP3FrameInfo info;
		MP3GetLastFrameInfo(s->mem, &info);
		if (s->dsp)
			mp3_dsp_frame_end(s->dsp, n);
		channels = info.nChans;
		ok = rc == ERR_MP3_NONE && (channels == 1 || channels == 2) &&
		        info.samprate == (int)s->rate && info.outputSamps == (int)n * channels;
		helix_frame(ok);
	} else
#endif
	{
		s->ext.pInputBuffer = s->frame_buf;
		s->ext.inputBufferCurrentLength = (int32)f.frame_len;
		s->ext.inputBufferMaxLength = 0;
		s->ext.inputBufferUsedLength = 0;
		s->ext.pOutputBuffer = s->pcm_buf;
		s->ext.outputFrameSize = (int32)(sizeof(s->pcm_buf) / sizeof(s->pcm_buf[0]));
		ERROR_CODE e = s->pv->frame(&s->ext, s->mem);
		channels = s->ext.num_channels;
		ok = e == NO_DECODING_ERROR && s->ext.outputFrameSize > 0;
	}
	if (!ok) {
		/* A damaged frame becomes silence, so the timing stays right. */
		memset(s->pcm_buf, 0, (size_t)n * s->ch * sizeof(int16_t));
	} else if (channels != s->ch) {
		/* A frame with the other channel mode: convert in place. */
		if (s->ch == 2) {
			for (uint32_t i = n; i-- > 0;)
				s->pcm_buf[2 * i] = s->pcm_buf[2 * i + 1] = s->pcm_buf[i];
		} else {
			for (uint32_t i = 0; i < n; i++)
				s->pcm_buf[i] =
				        (int16_t)(((int32_t)s->pcm_buf[2 * i] + s->pcm_buf[2 * i + 1]) >> 1);
		}
	}
	s->pcm.len = n;
	s->pcm.pos = 0;
	return 1;
}

static bool direct(const struct mp3 *s) {
#ifdef FW89_HELIX
	return s->direct;
#else
	(void)s;
	return false;
#endif
}

static long mp3_decode(void *state, int16_t *pcm, size_t max) {
	struct mp3 *s = state;
	size_t done = 0;

	while (done < max && !dec_pcm_ended(&s->pcm)) {
		done += dec_pcm_take(&s->pcm, direct(s) ? NULL : pcm + done * s->ch, max - done);
		if (done == max || dec_pcm_ended(&s->pcm))
			break;
		if (direct(s) && max - done < s->spf)
			break; /* whole frames only: the sink has had their granules */
		long r = next_frame(s);
		if (r < 0)
			return done ? (long)done : r;
		if (r == 0)
			break;
	}
	return (long)done;
}

/* Walks frame headers from (frame, off) to target; false if the scan limit or the end comes
 * first. Records index entries on the way. */
static bool scan_to(struct mp3 *s, uint64_t frame, uint64_t off, uint64_t target) {
	struct tags_mpeg_frame f;
	uint64_t start = off;

	din_seek(&s->in, off);
	while (frame < target) {
		if (din_tell(&s->in) - start > DEC_SEEK_SCAN_MAX)
			return false;
		if (din_need(&s->in, 4) < 4)
			return false;
		if (!tags_mpeg_frame(din_ptr(&s->in), &f) || !same_stream(s, &f)) {
			if (!sync(s, &f, false, MP3_SYNC_SEARCH))
				return false;
		}
		dec_seekidx_add(&s->idx, frame, din_tell(&s->in));
		din_skip(&s->in, f.frame_len);
		frame++;
	}
	s->frame = frame;
	return true;
}

static long mp3_seek(void *state, uint32_t ms) {
	struct mp3 *s = state;
	uint64_t sample = (uint64_t)ms * s->rate / 1000 + s->start_skip;
	uint64_t target = sample / s->spf;
	uint64_t frames = s->xing_frames ? s->xing_frames : 1;
	/* Enough frames to refill the bit reservoir (511 bytes, 255 for MPEG-2), which VBR frames
	 * of silence (MPEG-1 at 32 kbit/s: 96 bytes and more) can spread over six; plus one for the
	 * overlap. */
	const uint32_t preroll = 7;
	uint64_t at_frame, at_off;
	struct tags_mpeg_frame f;

	if (target >= frames) {
		target = frames - 1;
		sample = target * s->spf;
	}
	uint64_t from = target > preroll ? target - preroll : 0;
	uint32_t skip = (uint32_t)((target - from) * s->spf + sample % s->spf);
	bool exact;

	if (!dec_seekidx_find(&s->idx, from, &at_frame, &at_off)) {
		at_frame = 0;
		at_off = s->first;
	}
	if (s->frame <= from && s->frame > at_frame && s->pcm.pos >= s->pcm.len) {
		at_frame = s->frame;
		at_off = din_tell(&s->in);
	}
	exact = scan_to(s, at_frame, at_off, from);
	if (!exact && !s->in.error) {
		uint64_t off;
		if (s->cbr) {
			uint64_t bytes = s->end - s->first;
			off = s->first + bytes * from / frames;
		} else if (s->has_toc) {
			/* Table of contents: 100 points, each a fraction of the file in 1/256. */
			uint64_t pm = from * 1000 / frames; /* per mille */
			unsigned i = (unsigned)(pm / 10);
			uint32_t a = i < 100 ? s->toc[i] : 256;
			uint32_t b = i + 1 < 100 ? s->toc[i + 1] : 256;
			uint64_t fr = (uint64_t)a * 10 + ((uint64_t)b - a) * (pm % 10);
			uint64_t bytes = s->xing_bytes ? s->xing_bytes : s->end - s->first;
			off = s->first + bytes * fr / 2560;
		} else {
			off = s->first + (s->end - s->first) * from / frames;
		}
		if (off > 2)
			off -= 2; /* frame starts move by a byte with padding */
		din_seek(&s->in, off);
		if (!sync(s, &f, false, MP3_SYNC_SEARCH) && !s->in.error)
			din_seek(&s->in, s->end);
		s->frame = from;
	}
	if (s->in.error)
		return DEC_ERR_IO;
#ifdef FW89_HELIX
	if (s->helix) {
		/* Freed first: the fast memory takes one decoder. Helix refuses a NULL one. */
		MP3FreeDecoder(s->mem);
		s->mem = helix_new(NULL);
		if (!s->mem)
			return DEC_ERR_NOMEM;
		helix_limit(s);
		if (s->dsp)
			mp3_dsp_attach(s->dsp, s->mem);
	} else
#endif
		s->pv->reset(s->mem);
	s->pcm.len = s->pcm.pos = 0;
	s->pcm.skip = skip;
	uint64_t pos = (uint64_t)target * s->spf + (sample % s->spf);
	pos = pos > s->start_skip ? pos - s->start_skip : 0;
	s->pcm.done = pos;
	return (long)(pos * 1000 / s->rate);
}

static void mp3_close(void *state) {
#ifdef FW89_HELIX
	if (((struct mp3 *)state)->helix) {
		MP3FreeDecoder(((struct mp3 *)state)->mem);
		mp3_dsp_free(((struct mp3 *)state)->dsp);
		return;
	}
#endif
	free(((struct mp3 *)state)->mem);
	dec_pvmp3_close();
}

#ifdef FW89_HELIX
static int helix_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	((struct mp3 *)state)->helix = true;
	return mp3_open(state, rd, p);
}

static int mp3_mono(void *state, unsigned out_rate) {
	struct mp3 *s = state;

	if (!s->mono_rate)
		s->stream_ch = s->ch;
	s->mono_rate = out_rate;
	s->ch = s->pcm.ch = out_rate ? 1 : s->stream_ch;
	helix_limit(s);
	return DEC_OK;
}

const struct dec_backend dec_helix_mp3 = {
        .name = "helix-mp3",
        .rank = DEC_RANK_ARM,
        .format = TAGS_FMT_MP3,
        .state_size = sizeof(struct mp3),
        .open = helix_open,
        .info = mp3_info,
        .decode = mp3_decode,
        .seek = mp3_seek,
        .close = mp3_close,
        .mono = mp3_mono,
};
#endif

const struct dec_backend dec_backend_mp3 = {
        .name = "pvmp3",
        .format = TAGS_FMT_MP3,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct mp3),
        .open = mp3_open,
        .info = mp3_info,
        .decode = mp3_decode,
        .seek = mp3_seek,
        .close = mp3_close,
};

#ifdef FW89_HELIX
static int mp3_dsp_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct mp3 *s = state;

	if (!dec_mp3_dsp_ready())
		return DEC_ERR_UNSUPPORTED;
	s->dsp = mp3_dsp_new();
	if (!s->dsp)
		return DEC_ERR_NOMEM;
	s->helix = true;
	int ret = mp3_open(state, rd, p);
	if (ret != DEC_OK) {
		if (s->mem)
			MP3FreeDecoder(s->mem);
		s->mem = NULL;
		mp3_dsp_free(s->dsp);
		s->dsp = NULL;
	}
	return ret;
}

static int mp3_direct(void *state, dec_direct_sink sink, void *ctx) {
	struct mp3 *s = state;

	mp3_dsp_direct(s->dsp, sink, ctx);
	s->direct = sink != NULL;
	return DEC_OK;
}

const struct dec_backend dec_backend_mp3_dsp = {
        .name = "mp3-dsp",
        .format = TAGS_FMT_MP3,
        .rank = DEC_RANK_DSP,
        .state_size = sizeof(struct mp3),
        .open = mp3_dsp_open,
        .info = mp3_info,
        .decode = mp3_decode,
        .seek = mp3_seek,
        .close = mp3_close,
        .direct = mp3_direct,
};
#endif
