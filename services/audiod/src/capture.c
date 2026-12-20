/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audiod/capture.h"

struct block {
	uint64_t t_us;
	uint16_t n;
	int16_t pcm[AUDIOD_CAPTURE_BLOCK_MAX];
};

struct audiod_capture {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	unsigned int refs, rate, cap;
	unsigned int rd, count;
	uint32_t dropped;
	bool held; /* the newest block waits for its successor's time */
	bool ended;
	int why;
	struct block blocks[];
};

struct audiod_capture *audiod_capture_create(unsigned int rate, unsigned int blocks) {
	if (!rate || !blocks)
		return NULL;
	struct audiod_capture *c = calloc(1, sizeof(*c) + blocks * sizeof(struct block));
	if (!c)
		return NULL;
	pthread_mutex_init(&c->mu, NULL);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&c->cv, &attr);
	pthread_condattr_destroy(&attr);
	c->refs = 1;
	c->rate = rate;
	c->cap = blocks;
	return c;
}

void audiod_capture_ref(struct audiod_capture *c) {
	pthread_mutex_lock(&c->mu);
	c->refs++;
	pthread_mutex_unlock(&c->mu);
}

void audiod_capture_unref(struct audiod_capture *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->mu);
	bool last = !--c->refs;
	pthread_mutex_unlock(&c->mu);
	if (last) {
		pthread_mutex_destroy(&c->mu);
		pthread_cond_destroy(&c->cv);
		free(c);
	}
}

unsigned int audiod_capture_rate(const struct audiod_capture *c) {
	return c->rate;
}

void audiod_capture_put(struct audiod_capture *c, const int16_t *pcm, size_t n, uint64_t t_us) {
	if (n > AUDIOD_CAPTURE_BLOCK_MAX)
		n = AUDIOD_CAPTURE_BLOCK_MAX;
	pthread_mutex_lock(&c->mu);
	if (c->ended || c->count == c->cap) {
		c->dropped++;
	} else {
		/* Each block is read after it is ready, so its successor's time less the successor's
		   length bounds its own too: a single late read takes the earlier of the two. */
		uint64_t d = (uint64_t)n * 1000000u / c->rate;
		if (c->held && t_us >= d) {
			struct block *p = &c->blocks[(c->rd + c->count - 1) % c->cap];
			if (t_us - d < p->t_us)
				p->t_us = t_us - d;
		}
		c->held = true;
		struct block *b = &c->blocks[(c->rd + c->count) % c->cap];
		b->t_us = t_us;
		b->n = (uint16_t)n;
		memcpy(b->pcm, pcm, n * sizeof(*pcm));
		c->count++;
		pthread_cond_broadcast(&c->cv);
	}
	pthread_mutex_unlock(&c->mu);
}

void audiod_capture_end(struct audiod_capture *c, int why) {
	pthread_mutex_lock(&c->mu);
	if (!c->ended) {
		c->ended = true;
		c->held = false;
		c->why = why ? why : -EPIPE;
	}
	pthread_cond_broadcast(&c->cv);
	pthread_mutex_unlock(&c->mu);
}

long audiod_capture_read(
        struct audiod_capture *c, int16_t *pcm, size_t cap, uint64_t *t_us, int timeout_ms) {
	struct timespec until;
	clock_gettime(CLOCK_MONOTONIC, &until);
	if (timeout_ms > 0) {
		until.tv_sec += timeout_ms / 1000;
		until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
		if (until.tv_nsec >= 1000000000L) {
			until.tv_sec++;
			until.tv_nsec -= 1000000000L;
		}
	}
	long ret = 0;
	pthread_mutex_lock(&c->mu);
	for (;;) {
		if (c->count > (c->held ? 1u : 0u)) {
			struct block *b = &c->blocks[c->rd];
			size_t n = b->n < cap ? b->n : cap;
			memcpy(pcm, b->pcm, n * sizeof(*pcm));
			if (t_us)
				*t_us = b->t_us;
			c->rd = (c->rd + 1) % c->cap;
			c->count--;
			ret = (long)n;
			break;
		}
		if (c->ended) {
			ret = c->why;
			break;
		}
		if (!timeout_ms)
			break;
		if (timeout_ms < 0)
			pthread_cond_wait(&c->cv, &c->mu);
		else if (pthread_cond_timedwait(&c->cv, &c->mu, &until) == ETIMEDOUT &&
		         c->count <= (c->held ? 1u : 0u) && !c->ended)
			break;
	}
	pthread_mutex_unlock(&c->mu);
	return ret;
}

uint32_t audiod_capture_dropped(struct audiod_capture *c) {
	pthread_mutex_lock(&c->mu);
	uint32_t n = c->dropped;
	pthread_mutex_unlock(&c->mu);
	return n;
}
