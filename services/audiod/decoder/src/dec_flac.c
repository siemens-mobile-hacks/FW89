/* SPDX-License-Identifier: MIT */
/* Native FLAC through dr_flac. */
#include <string.h>

#include "arm_codecs.h"
#include "dr_flac.h"
#include "internal.h"

/* FLAC's subset limit; larger blocks would make dr_flac allocate up to 512 KiB. */
#define FLAC_MAX_BLOCK 16384

struct flac {
	const struct dec_reader *rd;
	uint64_t start, size; /* the stream, from "fLaC" to the end of the file */
	uint64_t pos;         /* relative to start */
	drflac *f;
	uint64_t frames;
	uint32_t rate;
	uint8_t ch;
	uint32_t bitrate;
	bool error; /* a read failed; dr_flac takes it for the end */
};

static size_t cb_read(void *user, void *buf, size_t n) {
	struct flac *s = user;

	if (s->pos >= s->size)
		return 0;
	if (n > s->size - s->pos)
		n = (size_t)(s->size - s->pos);
	ssize_t r = dec_pread_some(s->rd, buf, n, s->start + s->pos);
	if (r <= 0) {
		s->error = r < 0;
		return 0;
	}
	s->pos += (uint64_t)r;
	return (size_t)r;
}

static drflac_bool32 cb_seek(void *user, int offset, drflac_seek_origin origin) {
	struct flac *s = user;
	int64_t to;

	switch (origin) {
		case DRFLAC_SEEK_SET:
			to = offset;
			break;
		case DRFLAC_SEEK_CUR:
			to = (int64_t)s->pos + offset;
			break;
		default:
			to = (int64_t)s->size + offset;
			break;
	}
	if (to < 0 || (uint64_t)to > s->size)
		return DRFLAC_FALSE;
	s->pos = (uint64_t)to;
	return DRFLAC_TRUE;
}

static drflac_bool32 cb_tell(void *user, drflac_int64 *cursor) {
	*cursor = (drflac_int64)((struct flac *)user)->pos;
	return DRFLAC_TRUE;
}

static int flac_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct flac *s = state;
	uint8_t h[4 + 4 + 18];

	s->rd = rd;
	s->start = p->audio_start;
	s->size = p->size > p->audio_start ? p->size - p->audio_start : 0;
	/* STREAMINFO is always the first block: check the limits before dr_flac allocates. */
	if (!dec_pread(rd, h, sizeof(h), s->start))
		return DEC_ERR_FORMAT;
	if (memcmp(h, "fLaC", 4) != 0 || (h[4] & 0x7F) != 0)
		return DEC_ERR_FORMAT;
	unsigned max_block = dec_be16(h + 10);
	unsigned ch = ((h[20] >> 1) & 7) + 1;
	if (max_block > FLAC_MAX_BLOCK || ch > 2)
		return DEC_ERR_UNSUPPORTED;
	s->f = drflac_open(cb_read, cb_seek, cb_tell, s, NULL);
	if (!s->f)
		return s->error ? DEC_ERR_IO : DEC_ERR_CORRUPT;
	if (s->f->channels < 1 || s->f->channels > 2 || s->f->sampleRate == 0 ||
	        s->f->maxBlockSizeInPCMFrames > FLAC_MAX_BLOCK) {
		drflac_close(s->f);
		return DEC_ERR_UNSUPPORTED;
	}
	s->frames = s->f->totalPCMFrameCount;
	s->rate = s->f->sampleRate;
	s->ch = s->f->channels;
	if (s->frames && p->audio_end > p->audio_start)
		s->bitrate = (uint32_t)((p->audio_end - p->audio_start) * 8 * s->rate / s->frames);
	return DEC_OK;
}

static void flac_info(void *state, struct dec_info *out) {
	struct flac *s = state;

	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_FLAC;
	out->channels = s->ch;
	out->sample_rate = s->rate;
	out->frames = s->frames;
	out->duration_ms = (uint32_t)(s->frames * 1000 / s->rate);
	out->bitrate = s->bitrate;
	out->seekable = s->frames != 0;
}

static long flac_decode(void *state, int16_t *pcm, size_t max) {
	struct flac *s = state;

	if (s->error)
		return DEC_ERR_IO;
	long n = (long)drflac_read_pcm_frames_s16(s->f, max, pcm);
	return n == 0 && s->error ? DEC_ERR_IO : n;
}

static long flac_seek(void *state, uint32_t ms) {
	struct flac *s = state;
	uint64_t frame = (uint64_t)ms * s->rate / 1000;

	if (frame > s->frames)
		frame = s->frames;
	s->error = false;
	if (!drflac_seek_to_pcm_frame(s->f, frame))
		return s->error ? DEC_ERR_IO : DEC_ERR_CORRUPT;
	return (long)(frame * 1000 / s->rate);
}

static void flac_close(void *state) {
	drflac_close(((struct flac *)state)->f);
}

const struct dec_backend dec_backend_flac = {
        .name = "dr_flac",
        .format = TAGS_FMT_FLAC,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct flac),
        .open = flac_open,
        .info = flac_info,
        .decode = flac_decode,
        .seek = flac_seek,
        .close = flac_close,
};

long dec_drflac_frames(const uint8_t *buf, size_t n, uint32_t block, int16_t *pcm) {
	drflac *f = drflac_open_memory(buf, n, NULL);
	if (!f)
		return DEC_ERR_CORRUPT;
	long got = (long)drflac_read_pcm_frames_s16(f, block, pcm);
	drflac_close(f);
	return got;
}
