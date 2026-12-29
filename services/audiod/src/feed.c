/* SPDX-License-Identifier: MIT */
/* audiod/feed.h: a reference-counted byte ring between a writer and audiod's decoder. */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/feed.h"
#include <tags/tags.h>

#include "thread.h"

/* Bounds the stream for the decoders (a feed has no size); large enough never to be reached,
   small enough that their duration arithmetic doesn't overflow. */
#define FEED_END ((uint64_t)1 << 40)

struct audiod_feed {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	unsigned int refs;
	struct audiod_feed_info info;
	uint8_t *buf;
	size_t cap;
	uint64_t wr;  /* bytes written */
	uint64_t pos; /* the reader's position */
	uint64_t hi;  /* the furthest the reader has read */
	uint32_t wait_us; /* only accessed by the reader */
	bool ended, aborted, read_aborted;
};

struct audiod_feed *audiod_feed_create(size_t cap, const struct audiod_feed_info *info) {
	if (!info)
		return NULL;
	size_t ahead = info->format == TAGS_FMT_FLAC ? AUDIOD_FEED_FLAC_LOOKAHEAD :
	                                              AUDIOD_FEED_LOOKAHEAD;
	if (cap <= AUDIOD_FEED_BACK + ahead)
		return NULL;
	struct audiod_feed *f = calloc(1, sizeof(*f));
	if (!f)
		return NULL;
	f->buf = malloc(cap);
	if (!f->buf) {
		free(f);
		return NULL;
	}
	f->cap = cap;
	f->refs = 1;
	f->info = *info;
	pthread_mutex_init(&f->mu, NULL);
	pthread_cond_init(&f->cv, NULL);
	return f;
}

void audiod_feed_ref(struct audiod_feed *f) {
	pthread_mutex_lock(&f->mu);
	f->refs++;
	pthread_mutex_unlock(&f->mu);
}

void audiod_feed_unref(struct audiod_feed *f) {
	if (!f)
		return;
	pthread_mutex_lock(&f->mu);
	unsigned int left = --f->refs;
	pthread_mutex_unlock(&f->mu);
	if (left)
		return;
	pthread_cond_destroy(&f->cv);
	pthread_mutex_destroy(&f->mu);
	free(f->buf);
	free(f);
}

void audiod_feed_info(const struct audiod_feed *f, struct audiod_feed_info *out) {
	*out = f->info;
}

/* The oldest byte the reader may still seek back to. Lock held. */
static uint64_t kept_from(const struct audiod_feed *f) {
	uint64_t from = f->hi > AUDIOD_FEED_BACK ? f->hi - AUDIOD_FEED_BACK : 0;
	return f->pos < from ? f->pos : from;
}

static size_t room_locked(const struct audiod_feed *f) {
	return f->cap - (size_t)(f->wr - kept_from(f));
}

static void copy_in(struct audiod_feed *f, const uint8_t *src, size_t n) {
	while (n) {
		size_t at = (size_t)(f->wr % f->cap), run = f->cap - at;
		if (run > n)
			run = n;
		memcpy(f->buf + at, src, run);
		f->wr += run;
		src += run;
		n -= run;
	}
}

int audiod_feed_put(
        struct audiod_feed *f, const void *hdr, size_t hlen, const void *data, size_t len) {
	int err = 0;

	pthread_mutex_lock(&f->mu);
	if (f->aborted || f->ended)
		err = -EPIPE;
	else if (room_locked(f) < hlen + len)
		err = -EAGAIN;
	else {
		if (hlen)
			copy_in(f, hdr, hlen);
		if (len)
			copy_in(f, data, len);
		pthread_cond_broadcast(&f->cv);
	}
	pthread_mutex_unlock(&f->mu);
	return err;
}

size_t audiod_feed_room(struct audiod_feed *f) {
	pthread_mutex_lock(&f->mu);
	size_t n = room_locked(f);
	pthread_mutex_unlock(&f->mu);
	return n;
}

size_t audiod_feed_queued(struct audiod_feed *f) {
	size_t bytes;
	audiod_feed_pending(f, 0, &bytes);
	return bytes;
}

int audiod_feed_pending(struct audiod_feed *f, size_t header, size_t *bytes) {
	pthread_mutex_lock(&f->mu);
	uint64_t pos = f->pos > header ? f->pos : header;
	*bytes = f->wr > pos ? (size_t)(f->wr - pos) : 0;
	int rc = f->aborted ? -EPIPE : 0;
	pthread_mutex_unlock(&f->mu);
	return rc;
}

static void set_flag(struct audiod_feed *f, bool *flag) {
	pthread_mutex_lock(&f->mu);
	*flag = true;
	pthread_cond_broadcast(&f->cv);
	pthread_mutex_unlock(&f->mu);
}

void audiod_feed_end(struct audiod_feed *f) {
	set_flag(f, &f->ended);
}

void audiod_feed_abort(struct audiod_feed *f) {
	set_flag(f, &f->aborted);
}

bool audiod_feed_read_aborted(struct audiod_feed *f) {
	pthread_mutex_lock(&f->mu);
	bool cancelled = f->read_aborted;
	pthread_mutex_unlock(&f->mu);
	return cancelled;
}

uint32_t audiod_feed_wait_us(const struct audiod_feed *f) {
	return f->wait_us;
}

static ssize_t feed_read(void *ctx, void *buf, size_t n) {
	struct audiod_feed *f = ctx;
	ssize_t r;

	pthread_mutex_lock(&f->mu);
	while (!f->aborted && f->pos >= f->wr && !f->ended) {
		uint32_t before = audiod_now_us();
		pthread_cond_wait(&f->cv, &f->mu);
		f->wait_us += audiod_now_us() - before;
	}
	if (f->aborted) {
		f->read_aborted = true;
		r = -1;
	} else if (f->pos >= f->wr)
		r = 0;
	else {
		uint64_t avail = f->wr - f->pos;
		size_t at = (size_t)(f->pos % f->cap), run = f->cap - at;
		if (n > avail)
			n = (size_t)avail;
		if (run > n)
			run = n;
		memcpy(buf, f->buf + at, run);
		if (run < n)
			memcpy((uint8_t *)buf + run, f->buf, n - run);
		f->pos += n;
		if (f->pos > f->hi)
			f->hi = f->pos;
		r = (ssize_t)n;
		pthread_cond_broadcast(&f->cv);
	}
	pthread_mutex_unlock(&f->mu);
	return r;
}

static int feed_seek(void *ctx, uint64_t off) {
	struct audiod_feed *f = ctx;
	int r = 0;

	pthread_mutex_lock(&f->mu);
	/* Back only into the kept bytes; ahead freely (the read waits for the writer). */
	if (f->aborted || off < kept_from(f) || (f->wr > f->cap && off < f->wr - f->cap))
		r = -1;
	else
		f->pos = off;
	pthread_mutex_unlock(&f->mu);
	return r;
}

static uint64_t feed_size(void *ctx) {
	(void)ctx;
	return FEED_END;
}

void audiod_feed_reader(struct audiod_feed *f, struct dec_reader *out) {
	out->read = feed_read;
	out->seek = feed_seek;
	out->size = feed_size;
	out->ctx = f;
}

void audiod_feed_probe(const struct audiod_feed *f, struct dec_probe *out) {
	memset(out, 0, sizeof(*out));
	out->format = f->info.format;
	out->feed = true;
	out->channels = f->info.channels;
	out->sample_rate = f->info.sample_rate;
	out->bitrate = f->info.bitrate;
	out->audio_end = FEED_END;
	out->size = FEED_END;
}
