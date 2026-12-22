/* SPDX-License-Identifier: MIT */
/*
 * Ogg Vorbis through Tremor (lowmem), which does its own Ogg framing. A chained file plays
 * until a link changes the channel count or the sample rate.
 */
#include <stdio.h>
#include <string.h>

#include "internal.h"
#include "ivorbisfile.h"

struct vorbis {
	const struct dec_reader *rd;
	uint64_t start, size; /* the stream, after any leading ID3v2 tag */
	uint64_t pos;
	OggVorbis_File vf;
	uint32_t rate;
	uint8_t ch;
	bool seekable;
	bool ended;
	bool error; /* a read failed; Tremor takes it for the end */
	uint64_t frames;
	uint32_t bitrate;
};

static size_t cb_read(void *ptr, size_t size, size_t nmemb, void *user) {
	struct vorbis *s = user;
	size_t n;

	if (size == 0 || s->pos >= s->size)
		return 0;
	n = size * nmemb;
	if (n > s->size - s->pos)
		n = (size_t)(s->size - s->pos);
	ssize_t r = dec_pread_some(s->rd, ptr, n, s->start + s->pos);
	if (r < 0) {
		s->error = true;
		return 0;
	}
	s->pos += (uint64_t)r;
	return (size_t)r / size;
}

static int cb_seek(void *user, ogg_int64_t offset, int whence) {
	struct vorbis *s = user;
	int64_t to;

	switch (whence) {
		case SEEK_SET:
			to = offset;
			break;
		case SEEK_CUR:
			to = (int64_t)s->pos + offset;
			break;
		case SEEK_END:
			to = (int64_t)s->size + offset;
			break;
		default:
			return -1;
	}
	if (to < 0 || (uint64_t)to > s->size)
		return -1;
	s->pos = (uint64_t)to;
	return 0;
}

static int cb_close(void *user) {
	(void)user;
	return 0;
}

static long cb_tell(void *user) {
	return (long)((struct vorbis *)user)->pos;
}

static int vorbis_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct vorbis *s = state;
	const ov_callbacks cb = {cb_read, cb_seek, cb_close, cb_tell};
	vorbis_info *vi;

	s->rd = rd;
	s->start = p->audio_start;
	s->size = p->size > p->audio_start ? p->size - p->audio_start : 0;
	switch (ov_open_callbacks(s, &s->vf, NULL, 0, cb)) {
		case 0:
			break;
		case OV_EREAD:
			return DEC_ERR_IO;
		case OV_ENOTVORBIS:
			return s->error ? DEC_ERR_IO : DEC_ERR_FORMAT;
		case OV_EVERSION:
			return DEC_ERR_UNSUPPORTED;
		default:
			return s->error ? DEC_ERR_IO : DEC_ERR_CORRUPT;
	}
	vi = ov_info(&s->vf, -1);
	if (!vi || vi->channels < 1 || vi->channels > 2 || vi->rate <= 0) {
		ov_clear(&s->vf);
		return DEC_ERR_UNSUPPORTED;
	}
	s->ch = (uint8_t)vi->channels;
	s->rate = (uint32_t)vi->rate;
	s->seekable = ov_seekable(&s->vf) != 0;
	if (s->seekable) {
		ogg_int64_t total = ov_pcm_total(&s->vf, -1);
		s->frames = total > 0 ? (uint64_t)total : 0;
		/* ov_bitrate divides by the length, which a damaged file can give as 0. */
		long br = total > 0 ? ov_bitrate(&s->vf, -1) : 0;
		s->bitrate = br > 0 ? (uint32_t)br : 0;
	}
	if (!s->bitrate && vi->bitrate_nominal > 0)
		s->bitrate = (uint32_t)vi->bitrate_nominal;
	return DEC_OK;
}

static void vorbis_info_get(void *state, struct dec_info *out) {
	struct vorbis *s = state;

	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_VORBIS;
	out->channels = s->ch;
	out->sample_rate = s->rate;
	out->frames = s->frames;
	out->duration_ms = (uint32_t)(s->frames * 1000 / s->rate);
	out->bitrate = s->bitrate;
	out->seekable = s->seekable && s->frames;
}

static long vorbis_decode(void *state, int16_t *pcm, size_t max) {
	struct vorbis *s = state;
	size_t done = 0;
	unsigned holes = 0;

	if (s->error)
		return DEC_ERR_IO;
	while (done < max && !s->ended) {
		size_t bytes = (max - done) * s->ch * sizeof(int16_t);
		int link;
		long r = ov_read(
		        &s->vf, pcm + done * s->ch, bytes > 0x7FFF0000 ? 0x7FFF0000 : (int)bytes, &link);
		if (r == OV_HOLE && ++holes < 64)
			continue;
		if (r <= 0) {
			if (s->error)
				return done ? (long)done : DEC_ERR_IO;
			/* The end, or damage Tremor cannot get past. */
			if (r < 0 && done == 0)
				return r == OV_EREAD ? DEC_ERR_IO : DEC_ERR_CORRUPT;
			s->ended = true;
			break;
		}
		vorbis_info *vi = ov_info(&s->vf, -1);
		if (!vi || vi->channels != s->ch || (uint32_t)vi->rate != s->rate) {
			s->ended = true;
			break;
		}
		done += (size_t)r / (s->ch * sizeof(int16_t));
	}
	return (long)done;
}

static long vorbis_seek(void *state, uint32_t ms) {
	struct vorbis *s = state;
	uint64_t frame = (uint64_t)ms * s->rate / 1000;

	s->error = false;
	if (frame >= s->frames) {
		s->ended = true;
		return (long)(s->frames * 1000 / s->rate);
	}
	if (ov_pcm_seek(&s->vf, (ogg_int64_t)frame) != 0)
		return s->error ? DEC_ERR_IO : DEC_ERR_CORRUPT;
	s->ended = false;
	return (long)(frame * 1000 / s->rate);
}

static void vorbis_close(void *state) {
	ov_clear(&((struct vorbis *)state)->vf);
}

const struct dec_backend dec_backend_vorbis = {
        .name = "tremor",
        .format = TAGS_FMT_VORBIS,
        .rank = DEC_RANK_ARM,
        .state_size = sizeof(struct vorbis),
        .open = vorbis_open,
        .info = vorbis_info_get,
        .decode = vorbis_decode,
        .seek = vorbis_seek,
        .close = vorbis_close,
};
