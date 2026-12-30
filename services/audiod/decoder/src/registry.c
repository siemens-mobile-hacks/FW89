/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "internal.h"
#ifdef FW89_HELIX
#include "audiod/helix.h"
#endif

struct dec {
	const struct dec_backend *b;
	struct dec_info info;
	max_align_t state[];
};

static const struct dec_backend *backends[DEC_MAX_BACKENDS];
static unsigned n_backends;
static const struct dec_backend *preferred;
static bool force_dsp_codecs;

void dec_set_force_dsp_codecs(bool enable) {
	force_dsp_codecs = enable;
}

bool dec_force_dsp_codecs(void) {
	return force_dsp_codecs;
}

int dec_register(const struct dec_backend *b) {
	unsigned i;

	if (!b || !b->open || !b->info || !b->decode || !b->seek || !b->close)
		return DEC_ERR_ARG;
	for (i = 0; i < n_backends; i++)
		if (backends[i] == b)
			return DEC_OK;
	if (n_backends == DEC_MAX_BACKENDS)
		return DEC_ERR_ARG;
	/* Kept sorted by rank, highest first; equal ranks keep registration order. */
	for (i = n_backends; i > 0 && backends[i - 1]->rank < b->rank; i--)
		backends[i] = backends[i - 1];
	backends[i] = b;
	n_backends++;
	return DEC_OK;
}

void dec_unregister(const struct dec_backend *b) {
	if (preferred == b)
		preferred = NULL;
	for (unsigned i = 0; i < n_backends; i++) {
		if (backends[i] == b) {
			memmove(&backends[i], &backends[i + 1], (n_backends - i - 1) * sizeof(backends[0]));
			n_backends--;
			return;
		}
	}
}

#ifndef DEC_LIBRARY
void dec_set_library_ops(const struct dec_library_ops *ops) {
	(void)ops;
}
#endif

void dec_register_arm(void) {
	static const struct dec_backend *const arm[] = {
#ifdef DEC_HAVE_WAV
	        &dec_backend_wav,
#endif
	        &dec_backend_srt,
	        &dec_backend_imy,
#ifdef DEC_HAVE_FLAC
	        &dec_backend_flac,
#endif
#ifdef DEC_HAVE_VORBIS
	        &dec_backend_vorbis,
#endif
#ifdef DEC_HAVE_AMR
	        &dec_backend_amr_nb,
	        &dec_backend_amr_wb,
#endif
#if defined(FW89_HELIX) && !defined(DEC_HELIX_EXPLICIT)
	        /* Equal ARM ranks preserve this order. PacketVideo handles other AAC profiles. */
	        &dec_helix_mp3,
	        &dec_helix_aac,
	        &dec_helix_m4a,
#endif
#ifdef DEC_HAVE_MP3
	        &dec_backend_mp3,
#endif
#ifdef DEC_HAVE_AAC
	        &dec_backend_aac,
	        &dec_backend_m4a,
#endif
	        NULL,
	};
	for (unsigned i = 0; arm[i]; i++)
		dec_register(arm[i]);
}

const struct dec_backend *dec_backend_for(uint8_t format) {
	for (unsigned i = 0; i < n_backends; i++)
		if (backends[i]->format == format)
			return backends[i];
	return NULL;
}

const struct dec_backend *dec_backend_named(const char *name) {
	for (unsigned i = 0; i < n_backends; i++)
		if (strcmp(backends[i]->name, name) == 0)
			return backends[i];
	return NULL;
}

const struct dec_backend *dec_prefer(const struct dec_backend *b) {
	const struct dec_backend *old = preferred;
	preferred = b;
	return old;
}

static ssize_t probe_pread(void *ctx, void *buf, size_t n, uint64_t off) {
	return dec_pread_some(ctx, buf, n, off);
}

static uint8_t format_from_name(const char *name) {
	static const struct {
		const char *ext;
		uint8_t format;
	} map[] = {
	        {"mp3", TAGS_FMT_MP3},
	        {"aac", TAGS_FMT_AAC},
	        {"m4a", TAGS_FMT_M4A},
	        {"m4b", TAGS_FMT_M4A},
	        {"mp4", TAGS_FMT_M4A},
	        {"flac", TAGS_FMT_FLAC},
	        {"ogg", TAGS_FMT_VORBIS},
	        {"oga", TAGS_FMT_VORBIS},
	        {"wav", TAGS_FMT_WAV},
	        {"amr", TAGS_FMT_AMR},
	        {"awb", TAGS_FMT_AMR_WB},
	};
	const char *dot = name ? strrchr(name, '.') : NULL;

	if (!dot || strchr(dot, '/'))
		return TAGS_FMT_UNKNOWN;
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (strcasecmp(dot + 1, map[i].ext) == 0)
			return map[i].format;
	return TAGS_FMT_UNKNOWN;
}

int dec_probe(const struct dec_reader *rd, const char *name, struct dec_probe *out) {
	struct tags_io io;
	struct tags_options opt;
	struct tags *t;
	int r;

	memset(out, 0, sizeof(*out));
	if (!rd)
		return DEC_ERR_ARG;
	out->size = rd->size(rd->ctx);
	/* lib/tags finds the format and the stream info; its text fields are not needed here. */
	t = malloc(sizeof(*t));
	if (!t)
		return DEC_ERR_NOMEM;
	io.pread = probe_pread;
	io.ctx = (void *)rd;
	io.size = out->size;
	tags_options_default(&opt);
	opt.max_picture = 1;
	r = tags_read(&io, &opt, t);
	out->format = t->format;
	out->channels = t->channels;
	out->sample_rate = t->sample_rate;
	out->duration_ms = t->duration_ms;
	out->bitrate = t->bitrate;
	out->audio_start = t->audio_start;
	out->audio_end = t->audio_end;
	free(t);
	if (r == TAGS_ERR_IO)
		return DEC_ERR_IO;
	if (out->audio_end == 0)
		out->audio_end = out->size;
	if (out->format == TAGS_FMT_UNKNOWN)
		out->format = format_from_name(name);
	return out->format == TAGS_FMT_UNKNOWN ? DEC_ERR_FORMAT : DEC_OK;
}

#define MIN_RATE 4000 /* below it, a decode call has no whole frame at the output rate */

/* Opens b on the probed stream: DEC_OK, or b's error. */
static int try_open(struct dec **out, const struct dec_reader *rd, const struct dec_probe *p,
        const struct dec_backend *b) {
	struct dec *d = calloc(1, sizeof(*d) + b->state_size);
	int r;

	if (!d)
		return DEC_ERR_NOMEM;
	if (rd->seek(rd->ctx, 0) != 0) {
		free(d);
		return DEC_ERR_IO;
	}
	r = b->open(d->state, rd, p);
	if (r != DEC_OK) {
		free(d);
		return r;
	}
	d->b = b;
	b->info(d->state, &d->info);
	if (d->info.sample_rate < MIN_RATE) {
		dec_close(d);
		return DEC_ERR_UNSUPPORTED;
	}
	*out = d;
	return DEC_OK;
}

int dec_open(struct dec **out, const struct dec_reader *rd, const char *name) {
	struct dec_probe p;
	int r;

	*out = NULL;
	r = dec_probe(rd, name, &p);
	if (r != DEC_OK)
		return r;
	return dec_open_known(out, rd, &p);
}

int dec_open_known(struct dec **out, const struct dec_reader *rd, const struct dec_probe *p) {
	const struct dec_backend *first = preferred;
	int r, err = DEC_ERR_UNSUPPORTED;

	*out = NULL;
	if (!rd || !p)
		return DEC_ERR_ARG;
	if (first && first->format == p->format) {
		err = try_open(out, rd, p, first);
		if (err == DEC_OK || err == DEC_ERR_IO || err == DEC_ERR_NOMEM)
			return err;
	}
	for (unsigned i = 0; i < n_backends; i++) {
		const struct dec_backend *b = backends[i];
		if (b->format != p->format || b == first)
			continue;
		r = try_open(out, rd, p, b);
		if (r == DEC_OK)
			return DEC_OK;
		/* A lower-ranked backend may still take the stream (a busy DSP, an unsupported
		 * variant); a damaged or unreadable file stays that way. */
		err = r;
		if (r == DEC_ERR_IO || r == DEC_ERR_NOMEM)
			break;
	}
	return err;
}

int dec_open_with(struct dec **out, const struct dec_reader *rd, const char *name,
        const struct dec_backend *b) {
	struct dec_probe p;
	int r;

	*out = NULL;
	if (!b)
		return DEC_ERR_ARG;
	r = dec_probe(rd, name, &p);
	if (r != DEC_OK)
		return r;
	if (b->format != p.format)
		return DEC_ERR_FORMAT;
	return try_open(out, rd, &p, b);
}

void dec_get_info(const struct dec *d, struct dec_info *out) {
	*out = d->info;
}

const char *dec_backend_name(const struct dec *d) {
	return d->b->name;
}

int dec_set_mono(struct dec *d, unsigned out_rate) {
	return d->b->mono ? d->b->mono(d->state, out_rate) : DEC_ERR_UNSUPPORTED;
}

void dec_set_urgent(struct dec *d, bool low) {
	if (d->b->urgent)
		d->b->urgent(d->state, low);
}

int dec_set_passthrough(struct dec *d, dec_direct_sink sink, void *ctx, unsigned limit) {
	return d->b->passthrough ? d->b->passthrough(d->state, sink, ctx, limit) : DEC_ERR_UNSUPPORTED;
}

int dec_set_direct(struct dec *d, dec_direct_sink sink, void *ctx) {
	return d->b->direct ? d->b->direct(d->state, sink, ctx) : DEC_ERR_UNSUPPORTED;
}

long dec_decode(struct dec *d, int16_t *pcm, size_t max_frames) {
	if (!pcm && max_frames)
		return DEC_ERR_ARG;
	return d->b->decode(d->state, pcm, max_frames);
}

long dec_seek(struct dec *d, uint32_t ms) {
	if (!d->info.seekable)
		return DEC_ERR_UNSUPPORTED;
	return d->b->seek(d->state, ms);
}

void dec_close(struct dec *d) {
	if (!d)
		return;
	d->b->close(d->state);
	free(d);
}
