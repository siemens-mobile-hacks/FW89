/* SPDX-License-Identifier: MIT */
/*
 * AAC (LC, LTP, HE-AAC v1 and v2) through Helix or PacketVideo, from raw ADTS or ADIF (.aac) or
 * from MP4/M4A through FW89's demuxer (mp4.c). All feed raw access units with an
 * AudioSpecificConfig (from esds, or built from the first ADTS header or the ADIF header).
 *
 * ADIF (the phones' own ringtones) has no framing: each raw data block is as long as the decoder
 * finds it. Seeks go forward by decoding from the last indexed block; beyond AAC_ADIF_FORWARD
 * blocks they estimate the offset from the byte rate and resynchronise on a block that starts
 * with the stream's first element and decodes, with the two after it.
 *
 * PV assumes implicit SBR for AAC-LC at 24 kHz and below, so open() decodes the first access
 * units, looks at what the stream really carries, and initialises the decoder again with SBR
 * on or off. The PCM rate is the output rate (doubled when SBR is used). Without PV (arm_codecs.h)
 * Helix takes an LC stream by its header, an SBR one without its upper half.
 *
 * MP4 edit lists (the encoder's priming and padding) are applied as FFmpeg applies them.
 *
 * aac-dsp and m4a-dsp are Helix with the synthesis on the DSP (aac_helix_dsp.c, doc/aac-dsp.md).
 */
#include <stdlib.h>
#include <string.h>

#include "arm_codecs.h"
#include "internal.h"
#include "mp4.h"

#define AAC_MAX_AU       8192
#define AAC_AU_PAD       16 /* zeros after the access unit, for the bit reader */
#define AAC_IN_BUF       8192
#define AAC_SYNC         (64u * 1024)
/* The longest edit list start that is decoded from the first access unit: an encoder's priming is
 * two or three. A later start (a file cut without encoding it again) is sought. */
#define AAC_START_AUS    16
#define AAC_OUT          4096 /* 2048 frames of stereo (SBR doubles 1024) */
#define AAC_ADIF_BLOCK   2048 /* a raw data block of two channels is at most 1536 bytes */
#define AAC_ADIF_FORWARD 96   /* about 2 s of decoding forward, exact; further on a resync */
#define AAC_ADIF_TRIAL   3    /* blocks that must decode in a row at a resync point */
#define AAC_ADIF_TRIALS  16   /* resync points tried per resync, and AAC_ADIF_TRIALS^2 per track */
#define AOT_LC           2
#define AOT_LTP          4
#define AOT_PS           29

#ifdef FW89_HELIX
#include "aac_helix_dsp.h"
#include "audiod/aac_dsp.h"
#include "audiod/helix.h"
#include <libhelix-aac/aacdec.h>
#endif

struct aac {
	const struct dec_pvaac *pv; /* held; NULL: none */
#ifdef FW89_HELIX
	bool lc; /* open for Helix */
	bool helix;
	bool direct;
	dec_direct_sink raw;
	void *raw_ctx;
	struct aac_dsp *dsp;
#endif
	bool mp4;
	bool adif;
	uint8_t lead; /* ADIF: the first byte of a block, without its last bit */
	bool adif_end;
	uint32_t adif_trials; /* resync points tried since the open */
	void *mem;
	tPVMP4AudioDecoderExternal ext;
	uint8_t asc[MP4_ASC_MAX];
	uint32_t asc_len;
	bool aac_plus;
	/* ADTS */
	struct dec_in in;
	uint64_t first, end;
	struct tags_adts_frame h0;
	struct dec_seekidx idx;
	uint32_t blocks_left; /* raw data blocks still in au_buf */
	uint32_t au_used;
	/* MP4 */
	const struct dec_reader *rd;
	struct mp4_track trk;
	struct mp4_cursor cur;
	/* both */
	uint64_t au;     /* number of the next access unit */
	uint32_t au_len; /* bytes in au_buf */
	uint32_t rate;   /* output */
	uint8_t ch;      /* output */
	uint32_t spf;    /* output frames per access unit */
	uint32_t duration_ms;
	uint32_t bitrate;
	uint64_t start_skip;
	uint64_t total;
	uint64_t aus; /* access units in the stream (estimate for ADTS) */
	struct dec_pcm pcm;
	int16_t out[AAC_OUT];
	_Alignas(uint16_t) uint8_t au_buf[AAC_MAX_AU + AAC_AU_PAD];
	uint8_t in_buf[AAC_IN_BUF];
};

static void pv_free(struct aac *s) {
	free(s->mem);
	s->mem = NULL;
	if (s->pv)
		dec_pvaac_close();
	s->pv = NULL;
}

static const uint32_t rates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

static int init_decoder(struct aac *s, bool aac_plus) {
	memset(&s->ext, 0, sizeof(s->ext));
	s->ext.outputFormat = OUTPUTFORMAT_16PCM_INTERLEAVED;
	s->ext.desiredChannels = 2;
	s->ext.aacPlusEnabled = aac_plus;
	if (s->pv->init(&s->ext, s->mem) != MP4AUDEC_SUCCESS)
		return DEC_ERR_UNSUPPORTED;
	s->ext.pInputBuffer = s->asc;
	s->ext.inputBufferCurrentLength = (Int)s->asc_len;
	s->ext.inputBufferMaxLength = 0;
	s->ext.inputBufferUsedLength = 0;
	s->ext.remainderBits = 0;
	if (s->pv->config(&s->ext, s->mem) != MP4AUDEC_SUCCESS)
		return DEC_ERR_UNSUPPORTED;
	s->aac_plus = aac_plus;
	return DEC_OK;
}

static bool adts_ok(const struct aac *s, const struct tags_adts_frame *f) {
	return f->rate_index == s->h0.rate_index && f->object_type == s->h0.object_type &&
	       f->frame_len >= f->header_len;
}

/* Finds the next ADTS frame whose successor also parses (unless the stream ends first). */
static bool adts_sync(struct aac *s, struct tags_adts_frame *f, bool first) {
	uint64_t start = din_tell(&s->in);

	while (din_tell(&s->in) - start < AAC_SYNC) {
		if (din_need(&s->in, 7) < 7)
			return false;
		const uint8_t *b = din_ptr(&s->in);
		if (b[0] == 0xFF && tags_adts_frame(b, f) && f->frame_len >= f->header_len &&
		        (first || adts_ok(s, f))) {
			uint64_t at = din_tell(&s->in);
			uint8_t nb[7];
			struct tags_adts_frame g;
			if (at + f->frame_len + 7 > s->end)
				return true;
			if (dec_pread(s->in.rd, nb, 7, at + f->frame_len) && tags_adts_frame(nb, &g) &&
			        g.rate_index == f->rate_index && g.object_type == f->object_type) {
				din_seek(&s->in, at);
				return true;
			}
			din_seek(&s->in, at);
		}
		din_skip(&s->in, 1);
	}
	return false;
}

/* ADIF: the bytes from the current position that can hold the next block, into au_buf. */
static long adif_fill(struct aac *s) {
	uint32_t n = din_need(&s->in, AAC_ADIF_BLOCK);
	if (n == 0)
		return s->in.error ? DEC_ERR_IO : 0;
	memcpy(s->au_buf, din_ptr(&s->in), n);
	s->au_len = n;
	s->au_used = 0;
	s->blocks_left = 1;
	return 1;
}

/* Reads the next access unit into au_buf. 1, 0 at the end, or DEC_ERR_*. */
static long read_au(struct aac *s) {
	if (s->mp4) {
		uint64_t off;
		uint32_t size;
		if (!mp4_next(s->rd, &s->trk, &s->cur, &off, &size))
			return mp4_read_failed(&s->trk) ? DEC_ERR_IO : 0;
		if (size > AAC_MAX_AU)
			return DEC_ERR_CORRUPT;
		if (!dec_pread(s->rd, s->au_buf, size, off))
			return DEC_ERR_IO;
		s->au_len = size;
		s->au_used = 0;
		s->blocks_left = 1;
	} else if (s->adif) {
		if (s->adif_end)
			return s->in.error ? DEC_ERR_IO : 0;
		uint64_t at = din_tell(&s->in);
		long r = adif_fill(s);
		if (r <= 0)
			return r;
		dec_seekidx_add(&s->idx, s->au, at);
	} else {
		struct tags_adts_frame f;
		if (din_need(&s->in, 7) < 7)
			return s->in.error ? DEC_ERR_IO : 0;
		if (!tags_adts_frame(din_ptr(&s->in), &f) || !adts_ok(s, &f)) {
			if (!adts_sync(s, &f, false))
				return s->in.error ? DEC_ERR_IO : 0;
		}
		dec_seekidx_add(&s->idx, s->au, din_tell(&s->in));
		if (din_need(&s->in, f.frame_len) < f.frame_len)
			return s->in.error ? DEC_ERR_IO : 0;
		s->au_len = f.frame_len - f.header_len;
		memcpy(s->au_buf, din_ptr(&s->in) + f.header_len, s->au_len);
		din_skip(&s->in, f.frame_len);
		s->au_used = 0;
		/* With a CRC, multiple blocks carry position fields this framer doesn't read. */
		s->blocks_left = f.header_len == 7 ? f.raw_blocks : 1;
	}
	memset(s->au_buf + s->au_len, 0, AAC_AU_PAD);
	return 1;
}

/* Decodes one raw data block from au_buf into out. Returns the decoder status. */
static int decode_block(struct aac *s) {
	s->ext.pInputBuffer = s->au_buf + s->au_used;
	s->ext.inputBufferCurrentLength = (Int)(s->au_len - s->au_used);
	s->ext.inputBufferMaxLength = 0;
	s->ext.inputBufferUsedLength = 0;
	s->ext.remainderBits = 0;
	s->ext.pOutputBuffer = s->out;
	s->ext.pOutputBuffer_plus = &s->out[2048];
	s->ext.repositionFlag = false;
	s->ext.transforms = NULL;
	int e = s->pv->frame(&s->ext, s->mem);
	uint32_t used = (uint32_t)s->ext.inputBufferUsedLength;
	s->au_used = used > s->au_len - s->au_used ? s->au_len : s->au_used + used;
	if (s->blocks_left)
		s->blocks_left--;
	if (s->au_used >= s->au_len)
		s->blocks_left = 0;
	if (s->adif) {
		/* A block the decoder took nothing from would be read again forever. */
		din_skip(&s->in, s->au_used ? s->au_used : s->au_len);
		s->blocks_left = 0;
	}
	return e;
}

/* ADIF: whether AAC_ADIF_TRIAL blocks from at decode, each followed by a block start or the end.
 * Leaves the decoder in an undefined state. */
static bool adif_trial(struct aac *s, uint64_t at) {
	if (init_decoder(s, s->aac_plus) != DEC_OK)
		return false;
	for (unsigned i = 0; i < AAC_ADIF_TRIAL; i++) {
		din_seek(&s->in, at);
		if (adif_fill(s) != 1)
			return false;
		uint32_t n = s->au_len;
		if (decode_block(s) != MP4AUDEC_SUCCESS || s->au_used == 0)
			return false;
		at += s->au_used;
		if (at >= s->end)
			return true;
		if (s->au_used >= n || (s->au_buf[s->au_used] & 0xFE) != s->lead)
			return false;
	}
	return true;
}

/* ADIF: moves to the first resync point at or after from (within AAC_SYNC bytes and
 * AAC_ADIF_TRIALS trials, each a decoder init and up to AAC_ADIF_TRIAL blocks). */
static bool adif_resync(struct aac *s, uint64_t from) {
	unsigned int trials = 0;

	for (uint64_t at = from; at < s->end && at - from < AAC_SYNC; at++) {
		din_seek(&s->in, at);
		if (din_need(&s->in, 1) < 1)
			return false;
		if ((din_ptr(&s->in)[0] & 0xFE) != s->lead)
			continue;
		if (trials++ == AAC_ADIF_TRIALS || s->adif_trials == AAC_ADIF_TRIALS * AAC_ADIF_TRIALS)
			return false;
		s->adif_trials++;
		if (adif_trial(s, at)) {
			din_seek(&s->in, at);
			s->blocks_left = 0;
			return true;
		}
	}
	return false;
}

/* Next block of output into pcm. 1, 0 at the end, or DEC_ERR_*. */
static long next_frame(struct aac *s) {
	if (!s->blocks_left) {
		long r = read_au(s);
		if (r <= 0)
			return r;
		s->au++;
	}
#ifdef FW89_HELIX
	if (s->helix) {
		unsigned char *data = s->au_buf;
		int left = (int)s->au_len;
		if (s->dsp || s->raw) {
			uint32_t front = s->pcm.skip < s->spf ? s->pcm.skip : s->spf, keep = s->spf - front;
			if (s->pcm.total) {
				uint64_t rest = s->pcm.total > s->pcm.done ? s->pcm.total - s->pcm.done : 0;
				keep = rest < keep ? (uint32_t)rest : keep;
			}
			if (s->raw) {
				/* Keep the PCM cursor and index for position, preroll and
				 * seeking. A partial AU cannot represent a trim at its start.
				 * At the track's end the encoder's padding plays. */
				bool whole = !front && s->blocks_left == 1 &&
				             s->au_len && s->au_len <= 1536;
				struct dec_direct_granule g = {
				        .codec = DEC_DIRECT_RAW_AAC, .frames = keep,
				        .job = whole ? (uint16_t *)(void *)s->au_buf : NULL,
				        .words = whole ? (s->au_len + 1) / 2 : 0,
				        .head = whole ? s->au_len : 0,
				};
				if (keep)
					s->raw(s->raw_ctx, &g);
				s->blocks_left = 0;
				s->pcm.len = s->spf;
				s->pcm.pos = 0;
				return 1;
			}
			aac_dsp_frame(s->dsp, front, keep);
		}
		int rc = AACDecode(s->mem, &data, &left, s->out);
		AACFrameInfo info;
		AACGetLastFrameInfo(s->mem, &info);
		if (s->dsp)
			aac_dsp_frame_end(s->dsp);
		bool ok = rc == ERR_AAC_NONE && s->blocks_left == 1 && info.nChans == s->ch &&
		        info.sampRateOut == (int)s->rate && info.outputSamps == (int)(s->spf * s->ch);
		helix_frame(ok);
		if (!ok)
			memset(s->out, 0, (size_t)s->spf * s->ch * sizeof(*s->out));
		s->blocks_left = 0;
		s->pcm.len = s->spf;
		s->pcm.pos = 0;
		return 1;
	}
#endif
	int e = decode_block(s);
	uint32_t n = s->spf;
	if (e != MP4AUDEC_SUCCESS) {
		if (s->adif) {
			/* The block's end is lost with it: go on at the next block that decodes. */
			if (!adif_resync(s, din_tell(&s->in)) || init_decoder(s, s->aac_plus) != DEC_OK)
				s->adif_end = true;
		}
		memset(s->out, 0, (size_t)n * 2 * sizeof(int16_t));
	}
	if (s->ch == 1) {
		for (uint32_t i = 0; i < n; i++)
			s->out[i] = s->out[2 * i];
	}
	s->pcm.len = n;
	s->pcm.pos = 0;
	return 1;
}

static void rewind_stream(struct aac *s) {
	s->au = 0;
	s->blocks_left = 0;
	s->adif_end = false;
	if (s->mp4)
		mp4_seek_sample(s->rd, &s->trk, &s->cur, 0);
	else
		din_seek(&s->in, s->first);
}

/* Decodes the first access units to learn the real output format, then starts again. */
static int settle(struct aac *s) {
	int r = init_decoder(s, true);
	unsigned ok = 0;

	if (r != DEC_OK)
		return r;
	s->ch = 2;
	s->spf = 2048;
	for (unsigned i = 0; i < 3 && ok < 2; i++) {
		long n = read_au(s);
		if (n < 0)
			return (int)n;
		if (n == 0)
			break;
		if (decode_block(s) == MP4AUDEC_SUCCESS)
			ok++;
		s->blocks_left = 0;
	}
	if (ok == 0)
		return DEC_ERR_CORRUPT;
	int up = s->ext.aacPlusUpsamplingFactor == 2 ? 2 : 1;
	int ext_aot = s->ext.extendedAudioObjectType;
	bool sbr = up == 2 && ext_aot != AOT_LC && ext_aot != AOT_LTP;
	bool ps = ext_aot == AOT_PS;
	int enc_ch = s->ext.encodedChannels;
	/* The decoded frames report the output rate, doubled whenever SBR was assumed. */
	uint32_t trial_rate = (uint32_t)s->ext.samplingRate;
	r = init_decoder(s, sbr);
	if (r != DEC_OK)
		return r;
	s->rate = sbr || up == 1 ? trial_rate : trial_rate / 2;
	s->spf = sbr ? 2048 : 1024;
	s->ch = (enc_ch >= 2 || ps) ? 2 : 1;
	if (s->rate == 0)
		return DEC_ERR_CORRUPT;
	rewind_stream(s);
	s->pcm.buf = s->out;
	s->pcm.ch = s->ch;
	return DEC_OK;
}

#ifdef FW89_HELIX
/* The output format of an LC stream as its AudioSpecificConfig has it. */
static int settle_lc(struct aac *s) {
	unsigned rate = (s->asc[0] & 7) << 1 | s->asc[1] >> 7, ch = s->asc[1] >> 3 & 15;

	if (s->asc_len < 2 || s->asc[0] >> 3 != AOT_LC || rate >= sizeof(rates) / sizeof(rates[0]) ||
	        ch < 1 || ch > 2)
		return DEC_ERR_UNSUPPORTED;
	s->rate = rates[rate];
	s->ch = (uint8_t)ch;
	s->spf = 1024;
	s->pcm.buf = s->out;
	s->pcm.ch = s->ch;
	return DEC_OK;
}
#endif

static int open_common(struct aac *s) {
	int r = dec_pvaac_open(&s->pv);
#ifdef FW89_HELIX
	if (r == DEC_ERR_UNSUPPORTED && s->lc)
		return settle_lc(s);
#endif
	if (r != DEC_OK)
		return r;
	/* PV's SBR bit reader fetches two bytes ahead, past the payload buffer that ends its
	 * state. */
	s->mem = calloc(1, s->pv->memory() + 4);
	r = s->mem ? settle(s) : DEC_ERR_NOMEM;
	if (r != DEC_OK)
		pv_free(s);
	return r;
}

static int adts_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct aac *s = state;
	struct tags_adts_frame f;

	s->end = p->audio_end;
	din_init(&s->in, rd, s->in_buf, sizeof(s->in_buf), p->audio_start, p->audio_end);
	if (!adts_sync(s, &f, true))
		return s->in.error ? DEC_ERR_IO : DEC_ERR_FORMAT;
	s->h0 = f;
	s->first = din_tell(&s->in);
	/* AudioSpecificConfig: object type, rate index, channel configuration. */
	s->asc[0] = (uint8_t)(f.object_type << 3 | f.rate_index >> 1);
	s->asc[1] = (uint8_t)((f.rate_index & 1) << 7 | (f.channels & 7) << 3);
	s->asc_len = 2;
	dec_seekidx_init(&s->idx, 43);
	int r = open_common(s);
	if (r != DEC_OK)
		return r;
	s->duration_ms = p->duration_ms;
	s->bitrate = p->bitrate;
	s->aus = (uint64_t)s->duration_ms * s->rate / 1000 / s->spf;
	return DEC_OK;
}

static int adif_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct aac *s = state;
	struct tags_adif_header h;

	ssize_t n = dec_pread_some(rd, s->au_buf, TAGS_ADIF_MAX, p->audio_start);
	if (n < 0)
		return DEC_ERR_IO;
	if (!tags_adif_header(s->au_buf, (size_t)n, &h))
		return DEC_ERR_FORMAT;
	/* One SCE or CPE: what the phones' files carry. More is refused like other multichannel. */
	if (h.elements != 1 || h.channels > 2)
		return DEC_ERR_UNSUPPORTED;
	s->adif = true;
	s->end = p->audio_end;
	s->first = p->audio_start + h.header_len;
	din_init(&s->in, rd, s->in_buf, sizeof(s->in_buf), s->first, p->audio_end);
	/* A block starts with its channel element (a fill element may come first, rarely). */
	s->lead = (uint8_t)(h.first_id << 5 | h.first_tag << 1);
	s->asc[0] = (uint8_t)(h.object_type << 3 | h.rate_index >> 1);
	s->asc[1] = (uint8_t)((h.rate_index & 1) << 7 | h.channels << 3);
	s->asc_len = 2;
	dec_seekidx_init(&s->idx, 43);
	int r = open_common(s);
	if (r != DEC_OK)
		return r;
	s->duration_ms = p->duration_ms;
	s->bitrate = p->bitrate;
	s->aus = (uint64_t)s->duration_ms * s->rate / 1000 / s->spf;
	return DEC_OK;
}

/* .aac: ADTS, or ADIF when the file starts with its header. */
static int aac_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	uint8_t b[4];

	if (dec_pread(rd, b, 4, p->audio_start) && memcmp(b, "ADIF", 4) == 0)
		return adif_open(state, rd, p);
	return adts_open(state, rd, p);
}

/* Access units decoded before a seek's target. One for the overlap; with SBR, PV's envelopes take
 * about eight after a reset to reach their level (before that the SBR band is up to 16 dB low). */
static uint32_t preroll(const struct aac *s) {
	return s->spf == 2048 ? 8 : 1;
}

/* The edit list's start in output frames, frames being the track's; false when it is past them. */
static bool edit_start(const struct aac *s, uint64_t frames, uint64_t *start) {
	uint64_t at = s->trk.edit_start > 0 ? (uint64_t)s->trk.edit_start : 0;
	uint64_t seconds = at / s->trk.timescale;

	*start = 0;
	if (!at)
		return true;
	if (seconds > frames / s->rate)
		return false;
	*start = seconds * s->rate + at % s->trk.timescale * s->rate / s->trk.timescale;
	return *start < frames;
}

static int m4a_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct aac *s = state;
	int r;

	s->mp4 = true;
	s->rd = rd;
	r = mp4_open_track(rd, p->size, &s->trk);
	if (r != DEC_OK)
		return r;
	if (s->trk.asc_len) {
		memcpy(s->asc, s->trk.asc, s->trk.asc_len);
		s->asc_len = s->trk.asc_len;
	} else {
		/* MPEG-2 AAC without a decoder config: LC from the sample entry. */
		unsigned i;
		for (i = 0; i < 13 && rates[i] != s->trk.sample_rate; i++)
			;
		if (i == 13 || s->trk.channels == 0 || s->trk.channels > 2)
			return DEC_ERR_UNSUPPORTED;
		s->asc[0] = (uint8_t)(AOT_LC << 3 | i >> 1);
		s->asc[1] = (uint8_t)((i & 1) << 7 | s->trk.channels << 3);
		s->asc_len = 2;
	}
	if (!mp4_seek_sample(rd, &s->trk, &s->cur, 0))
		return DEC_ERR_CORRUPT;
	r = open_common(s);
	if (r != DEC_OK)
		return r;
	s->aus = s->trk.samples;
	/* Edit list: priming at the start, padding at the end (in output samples). */
	uint64_t frames = s->aus * s->spf;
	if (!edit_start(s, frames, &s->start_skip)) {
		pv_free(s);
		return DEC_ERR_CORRUPT;
	}
	if (s->trk.edit_duration && s->trk.movie_timescale) {
		s->total = s->trk.edit_duration * s->rate / s->trk.movie_timescale;
		if (s->total + s->start_skip > frames)
			s->total = frames > s->start_skip ? frames - s->start_skip : 0;
	} else {
		s->total = 0;
	}
	uint64_t len = s->total ? s->total : frames;
	s->duration_ms = (uint32_t)(len * 1000 / s->rate);
	/* Cover art and other tracks don't take up any of an AAC sink's bitrate. */
	s->bitrate = s->trk.avg_bitrate;
	if (s->duration_ms) {
		uint64_t bytes = !s->bitrate && s->trk.media_bytes ? s->trk.media_bytes : p->size;
		uint64_t file_rate = bytes * 8000 / s->duration_ms;
		if (!s->bitrate || s->bitrate > file_rate)
			s->bitrate = (uint32_t)file_rate;
	}
	if (s->start_skip / s->spf > AAC_START_AUS) {
		s->au = s->start_skip / s->spf - preroll(s);
		if (!mp4_seek_sample(rd, &s->trk, &s->cur, (uint32_t)s->au)) {
			pv_free(s);
			return mp4_read_failed(&s->trk) ? DEC_ERR_IO : DEC_ERR_CORRUPT;
		}
	}
	s->pcm.skip = (uint32_t)(s->start_skip - s->au * s->spf);
	s->pcm.total = s->total;
	return DEC_OK;
}

static void aac_info(void *state, struct dec_info *out) {
	struct aac *s = state;

	memset(out, 0, sizeof(*out));
	out->format = s->mp4 ? TAGS_FMT_M4A : TAGS_FMT_AAC;
	out->channels = s->ch;
	out->sample_rate = s->rate;
	out->duration_ms = s->duration_ms;
	out->bitrate = s->bitrate;
	out->frames = s->total;
	out->seekable = s->duration_ms != 0;
}

static bool direct(const struct aac *s) {
#ifdef FW89_HELIX
	return s->direct;
#else
	(void)s;
	return false;
#endif
}

static long aac_decode(void *state, int16_t *pcm, size_t max) {
	struct aac *s = state;
	size_t done = 0;

	while (done < max && !dec_pcm_ended(&s->pcm)) {
		done += dec_pcm_take(&s->pcm, direct(s) ? NULL : pcm + done * s->ch, max - done);
		if (done == max || dec_pcm_ended(&s->pcm))
			break;
		if (direct(s) && max - done < s->spf)
			break; /* whole frames only: the sink has had their halves */
		long r = next_frame(s);
		if (r < 0)
			return done ? (long)done : r;
		if (r == 0)
			break;
	}
	return (long)done;
}

/* ADIF: from the last indexed block at or before target, or a resync near the estimated offset
 * when that is more than AAC_ADIF_FORWARD blocks before it. */
static void adif_seek_au(struct aac *s, uint64_t target) {
	uint64_t at_au, at_off, last_au, last_off;

	if (!dec_seekidx_find(&s->idx, target, &at_au, &at_off)) {
		at_au = 0;
		at_off = s->first;
	}
	if (target - at_au > AAC_ADIF_FORWARD && s->aus) {
		uint64_t off;
		if (dec_seekidx_find(&s->idx, UINT64_MAX, &last_au, &last_off) && last_au > 0)
			off = last_off + (last_off - s->first) * (target - last_au) / last_au;
		else
			off = s->first + (s->end - s->first) * target / s->aus;
		if (off < s->end && adif_resync(s, off)) {
			s->au = target;
			return;
		}
	}
	din_seek(&s->in, at_off);
	s->au = at_au;
}

/* ADTS: positions the input at access unit `target`, exactly when the index or a short scan
 * reaches it, else by the average byte rate. */
static void adts_seek_au(struct aac *s, uint64_t target) {
	uint64_t at_au, at_off;
	struct tags_adts_frame f;

	if (!dec_seekidx_find(&s->idx, target, &at_au, &at_off)) {
		at_au = 0;
		at_off = s->first;
	}
	din_seek(&s->in, at_off);
	const uint64_t scan_au = at_au, scan_off = at_off;
	while (at_au < target && din_tell(&s->in) - at_off <= DEC_SEEK_SCAN_MAX) {
		if (din_need(&s->in, 7) < 7)
			break;
		if (!tags_adts_frame(din_ptr(&s->in), &f) || !adts_ok(s, &f)) {
			if (!adts_sync(s, &f, false))
				break;
		}
		dec_seekidx_add(&s->idx, at_au, din_tell(&s->in));
		din_skip(&s->in, f.frame_len);
		at_au++;
	}
	if (at_au < target && s->aus && !s->in.error) {
		/* Estimated from the AU size the scan saw, or else from the stream's start. */
		uint64_t here = din_tell(&s->in), off;
		if (at_au > scan_au)
			off = here + (here - scan_off) * (target - at_au) / (at_au - scan_au);
		else
			off = s->first + (s->end - s->first) * target / s->aus;
		din_seek(&s->in, off < s->end ? off : s->end);
		if (!adts_sync(s, &f, false) && !s->in.error)
			din_seek(&s->in, s->end);
		at_au = target;
	}
	s->au = at_au;
}

static long aac_seek(void *state, uint32_t ms) {
	struct aac *s = state;
	uint64_t sample = (uint64_t)ms * s->rate / 1000 + s->start_skip;
#ifdef FW89_HELIX
	/* A sink can't start inside a frame it decodes itself. */
	if (s->raw)
		sample -= sample % s->spf;
#endif
	uint64_t target = sample / s->spf;

	if (s->aus && target >= s->aus) {
		target = s->aus - 1;
		sample = target * s->spf;
	}
	uint64_t from = target > preroll(s) ? target - preroll(s) : 0;
	if (s->mp4) {
		if (!mp4_seek_sample(s->rd, &s->trk, &s->cur, (uint32_t)from))
			return mp4_read_failed(&s->trk) ? DEC_ERR_IO : DEC_ERR_CORRUPT;
		s->au = from;
	} else if (s->adif) {
		adif_seek_au(s, from);
	} else {
		adts_seek_au(s, from);
	}
	if (s->in.error)
		return DEC_ERR_IO;
	s->adif_end = false;
	/* A fresh decoder rather than PVMP4AudioDecoderResetBuffer, which leaves SBR state behind:
	 * the output after a seek then does not depend on what was played before. */
#ifdef FW89_HELIX
	if (s->helix) {
		if (AACFlushCodec(s->mem) != ERR_AAC_NONE)
			return DEC_ERR_CORRUPT;
		if (s->dsp)
			aac_dsp_attach(s->dsp, s->mem, s->ch);
	} else
#endif
	{
		int r = init_decoder(s, s->aac_plus);
		if (r != DEC_OK)
			return r;
	}
	s->blocks_left = 0;
	s->pcm.len = s->pcm.pos = 0;
	s->pcm.skip = (uint32_t)((target - s->au) * s->spf + sample % s->spf);
	uint64_t pos = target * s->spf + sample % s->spf;
	pos = pos > s->start_skip ? pos - s->start_skip : 0;
	s->pcm.done = pos;
	return (long)(pos * 1000 / s->rate);
}

static void aac_close(void *state) {
#ifdef FW89_HELIX
	if (((struct aac *)state)->helix) {
		AACFreeDecoder(((struct aac *)state)->mem);
		aac_dsp_free(((struct aac *)state)->dsp);
		return;
	}
#endif
	pv_free(state);
}

#ifdef FW89_HELIX
static int helix_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct aac *s = state;
	/* An LC header can hide SBR or PS. Let the normal startup probe settle the
	 * actual format before handing the rewound raw access units to Helix. */
	if (p->format == TAGS_FMT_AAC) {
		uint8_t b[4];
		if (dec_pread(rd, b, sizeof(b), p->audio_start) && !memcmp(b, "ADIF", 4))
			return DEC_ERR_UNSUPPORTED;
	}
	s->lc = true;
	int r = p->format == TAGS_FMT_M4A ? m4a_open(state, rd, p) : adts_open(state, rd, p);
	if (r != DEC_OK)
		return r;
	pv_free(s);
	if (s->asc_len < 2 || (s->asc[0] >> 3) != AOT_LC || s->aac_plus || s->spf != 1024 ||
	        ((s->asc[1] >> 3) & 15) != s->ch || (!s->mp4 && s->h0.raw_blocks != 1))
		return DEC_ERR_UNSUPPORTED;
	s->mem = AACInitDecoder();
	if (!s->mem)
		return DEC_ERR_NOMEM;
	AACFrameInfo info = {.nChans = s->ch, .sampRateCore = (int)s->rate, .profile = AAC_PROFILE_LC};
	if (AACSetRawBlockParams(s->mem, 0, &info) != ERR_AAC_NONE) {
		AACFreeDecoder(s->mem);
		return DEC_ERR_UNSUPPORTED;
	}
	s->helix = true;
	return DEC_OK;
}

static int passthrough(void *state, dec_direct_sink sink, void *ctx, unsigned limit) {
	struct aac *s = state;
	/* helix_open has already excluded SBR, ADIF and non-LC profiles. */
	if (!limit || !s->bitrate || s->bitrate > limit || s->ch != 2 ||
	        (s->rate != 44100 && s->rate != 48000) || s->start_skip % 1024 ||
	        s->asc[0] != (s->rate == 44100 ? 0x12 : 0x11) ||
	        s->asc[1] != (s->rate == 44100 ? 0x10 : 0x90))
		return DEC_ERR_UNSUPPORTED;
	s->raw = sink;
	s->raw_ctx = ctx;
	s->direct = true;
	return DEC_OK;
}

static int aac_direct(void *state, dec_direct_sink sink, void *ctx) {
	struct aac *s = state;

	if (sink && !s->dsp)
		return DEC_ERR_UNSUPPORTED;
	s->raw = NULL;
	if (s->dsp)
		aac_dsp_direct(s->dsp, sink, ctx);
	s->direct = sink != NULL;
	return DEC_OK;
}

const struct dec_backend dec_helix_aac = {
        .name = "helix-aac",
        .rank = DEC_RANK_ARM,
        .format = TAGS_FMT_AAC,
        .state_size = sizeof(struct aac),
        .open = helix_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
        .passthrough = passthrough,
        .direct = aac_direct,
};

static int dsp_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct aac *s = state;

	if (!dec_aac_dsp_ready())
		return DEC_ERR_UNSUPPORTED;
	int ret = helix_open(state, rd, p);
	if (ret != DEC_OK)
		return ret;
	s->dsp = aac_dsp_new();
	if (!s->dsp) {
		AACFreeDecoder(s->mem);
		s->mem = NULL;
		return DEC_ERR_NOMEM;
	}
	aac_dsp_attach(s->dsp, s->mem, s->ch);
	return DEC_OK;
}

const struct dec_backend dec_backend_aac_dsp = {
        .name = "aac-dsp",
        .rank = DEC_RANK_DSP,
        .format = TAGS_FMT_AAC,
        .state_size = sizeof(struct aac),
        .open = dsp_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
        .passthrough = passthrough,
        .direct = aac_direct,
};

const struct dec_backend dec_backend_m4a_dsp = {
        .name = "m4a-dsp",
        .passthrough = passthrough,
        .rank = DEC_RANK_DSP,
        .format = TAGS_FMT_M4A,
        .state_size = sizeof(struct aac),
        .open = dsp_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
        .direct = aac_direct,
};

const struct dec_backend dec_helix_m4a = {
        .name = "helix-m4a",
        .rank = DEC_RANK_ARM,
        .format = TAGS_FMT_M4A,
        .state_size = sizeof(struct aac),
        .open = helix_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
        .passthrough = passthrough,
        .direct = aac_direct,
};
#endif

const struct dec_backend dec_backend_aac = {
        .name = "pvaac",
        .format = TAGS_FMT_AAC,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct aac),
        .open = aac_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
};

const struct dec_backend dec_backend_m4a = {
        .name = "pvaac",
        .format = TAGS_FMT_M4A,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct aac),
        .open = m4a_open,
        .info = aac_info,
        .decode = aac_decode,
        .seek = aac_seek,
        .close = aac_close,
};
