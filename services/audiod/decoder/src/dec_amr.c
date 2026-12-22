/* SPDX-License-Identifier: MIT */
/*
 * AMR-NB (.amr, "#!AMR\n") and AMR-WB (.awb, "#!AMR-WB\n") storage files (RFC 4867 section 5)
 * through opencore-amr. Frames carry no sync word, so seeking reads the frame headers from the
 * nearest known frame; the seek index keeps that short after the first pass.
 */
#include <string.h>

#include "internal.h"

/* DEC_AMR_NB_ONLY: the image's AMR-NB when AMR-WB is in the codecs package (DEC_AMR_WB_ONLY,
 * D131). */
#ifndef DEC_AMR_WB_ONLY
#define AMR_NB 1
#include "interf_dec.h"
#endif
#ifndef DEC_AMR_NB_ONLY
#define AMR_WB 1
#include "dec_if.h"
#endif

#define AMR_IN_BUF    2048
#define AMR_MAX_FRAME 61

/* Stored frame sizes with the table-of-contents byte, by frame type. */
static const uint8_t nb_size[16] = {13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1};
static const uint8_t wb_size[16] = {18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 1, 1, 1, 1, 1, 1};

/* Frames decoded and dropped before a seek target: the predictors and the postfilter carry
 * state across frames, which takes this long to settle (see doc/audiod-decoders.md). */
#ifndef AMR_PREROLL
#define AMR_PREROLL 16
#endif

struct amr {
	bool wb;
	void *dec;
	struct dec_in in;
	uint64_t data_start;
	uint64_t frame; /* number of the next frame to read */
	uint32_t rate;
	uint32_t frame_len; /* PCM frames per AMR frame: 160 or 320 */
	uint32_t duration_ms;
	uint32_t bitrate;
	struct dec_seekidx idx;
	struct dec_pcm pcm;
	int16_t pcm_buf[320];
	uint8_t in_buf[AMR_IN_BUF];
};

static void *amr_init(bool wb) {
#ifdef AMR_WB
	if (wb)
		return D_IF_init();
#endif
#ifdef AMR_NB
	if (!wb)
		return Decoder_Interface_init();
#endif
	return NULL;
}

static void amr_free(struct amr *s) {
	if (!s->dec)
		return;
#ifdef AMR_WB
	if (s->wb)
		D_IF_exit(s->dec);
#endif
#ifdef AMR_NB
	if (!s->wb)
		Decoder_Interface_exit(s->dec);
#endif
	s->dec = NULL;
}

static int amr_open_common(
        struct amr *s, const struct dec_reader *rd, const struct dec_probe *p, bool wb) {
	const char *magic = wb ? "#!AMR-WB\n" : "#!AMR\n";
	size_t mlen = strlen(magic);
	uint8_t h[9];

	if (!dec_pread(rd, h, mlen, p->audio_start))
		return DEC_ERR_FORMAT;
	if (memcmp(h, magic, mlen) != 0)
		return DEC_ERR_FORMAT;
	s->wb = wb;
	s->rate = wb ? 16000 : 8000;
	s->frame_len = wb ? 320 : 160;
	s->data_start = p->audio_start + mlen;
	s->duration_ms = p->duration_ms;
	s->bitrate = p->bitrate;
	s->dec = amr_init(wb);
	if (!s->dec)
		return DEC_ERR_NOMEM;
	din_init(&s->in, rd, s->in_buf, sizeof(s->in_buf), s->data_start, p->audio_end);
	dec_seekidx_init(&s->idx, 50);
	s->pcm.buf = s->pcm_buf;
	s->pcm.ch = 1;
	return DEC_OK;
}

#ifdef AMR_NB
static int amr_nb_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return amr_open_common(state, rd, p, false);
}
#endif

#ifdef AMR_WB
static int amr_wb_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	return amr_open_common(state, rd, p, true);
}
#endif

static void amr_info(void *state, struct dec_info *out) {
	struct amr *s = state;

	memset(out, 0, sizeof(*out));
	out->format = s->wb ? TAGS_FMT_AMR_WB : TAGS_FMT_AMR;
	out->channels = 1;
	out->sample_rate = s->rate;
	out->duration_ms = s->duration_ms;
	out->bitrate = s->bitrate;
	out->seekable = true;
}

/* Size of the frame at the current position, or 0 at the end. */
static uint32_t frame_size(struct amr *s) {
	if (din_need(&s->in, 1) < 1)
		return 0;
	unsigned ft = (din_ptr(&s->in)[0] >> 3) & 0xF;
	return s->wb ? wb_size[ft] : nb_size[ft];
}

static long next_frame(struct amr *s) {
	uint8_t frame[AMR_MAX_FRAME + 1];
	uint32_t size = frame_size(s);

	if (!s->dec)
		return DEC_ERR_NOMEM;
	if (size == 0)
		return s->in.error ? DEC_ERR_IO : 0;
	dec_seekidx_add(&s->idx, s->frame, din_tell(&s->in));
	uint32_t got = din_need(&s->in, size);
	if (got < size)
		return s->in.error ? DEC_ERR_IO : 0; /* a truncated last frame is dropped */
	/* The decoders may read a little past short frames (SID, NO_DATA); give them zeros. */
	memset(frame, 0, sizeof(frame));
	memcpy(frame, din_ptr(&s->in), size);
	din_skip(&s->in, size);
	int bfi = !(frame[0] & 0x04);
#ifdef AMR_WB
	if (s->wb)
		D_IF_decode(s->dec, frame, s->pcm_buf, bfi);
#endif
#ifdef AMR_NB
	if (!s->wb)
		Decoder_Interface_Decode(s->dec, frame, s->pcm_buf, bfi);
#endif
	s->frame++;
	s->pcm.len = s->frame_len;
	s->pcm.pos = 0;
	return 1;
}

static long amr_decode(void *state, int16_t *pcm, size_t max) {
	struct amr *s = state;
	size_t done = 0;

	while (done < max) {
		done += dec_pcm_take(&s->pcm, pcm + done, max - done);
		if (done == max)
			break;
		long r = next_frame(s);
		if (r < 0)
			return done ? (long)done : r;
		if (r == 0)
			break;
	}
	return (long)done;
}

static long amr_seek(void *state, uint32_t ms) {
	struct amr *s = state;
	uint64_t sample = (uint64_t)ms * s->rate / 1000;
	uint64_t target = sample / s->frame_len;
	uint64_t from = target > AMR_PREROLL ? target - AMR_PREROLL : 0, frame = 0, off = s->data_start;

	if (!dec_seekidx_find(&s->idx, from, &frame, &off)) {
		frame = 0;
		off = s->data_start;
	}
	/* Continue from the current position when it is closer. */
	if (s->frame <= from && s->frame > frame) {
		frame = s->frame;
		off = din_tell(&s->in);
	}
	din_seek(&s->in, off);
	while (frame < from) {
		uint32_t size = frame_size(s);
		if (size == 0)
			break;
		dec_seekidx_add(&s->idx, frame, din_tell(&s->in));
		din_skip(&s->in, size);
		frame++;
	}
	if (s->in.error)
		return DEC_ERR_IO;
	if (frame < from) /* past the end */
		sample = (uint64_t)frame * s->frame_len;
	s->frame = frame;
	s->pcm.len = s->pcm.pos = 0;
	s->pcm.skip = (uint32_t)(sample - frame * s->frame_len);
	/* A fresh decoder, so that the output does not depend on what was played before. Without
	 * memory for it the old one stays. */
	void *dec = amr_init(s->wb);

	if (!dec)
		return DEC_ERR_NOMEM;
	amr_free(s);
	s->dec = dec;
	return (long)(sample * 1000 / s->rate);
}

static void amr_close(void *state) {
	amr_free(state);
}

#ifdef AMR_NB
const struct dec_backend dec_backend_amr_nb = {
        .name = "opencore-amrnb",
        .format = TAGS_FMT_AMR,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct amr),
        .open = amr_nb_open,
        .info = amr_info,
        .decode = amr_decode,
        .seek = amr_seek,
        .close = amr_close,
};
#endif

#ifdef AMR_WB
const struct dec_backend dec_backend_amr_wb = {
        .name = "opencore-amrwb",
        .format = TAGS_FMT_AMR_WB,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct amr),
        .open = amr_wb_open,
        .info = amr_info,
        .decode = amr_decode,
        .seek = amr_seek,
        .close = amr_close,
};
#endif
