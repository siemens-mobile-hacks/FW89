/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audiod/capture.h"

/* The converter's offset (doc/hw/dsp-audio-el71.md, "Microphone") as a slow mean with this many
   fraction bits, taken off every sample: a high-pass at 10 Hz (16 kHz) or less. */
#define MEAN_BITS        14
#define MEAN_SHIFT(rate) ((rate) > 8000 ? 8 : 7)

/* Blocks whose read times set the stream's clock: 160 ms at 20 ms blocks. */
#define CLOCK_BLOCKS 8u

struct block {
	uint64_t t_us;
	uint16_t n;
	int16_t pcm[];
};

struct audiod_capture {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	unsigned int refs, rate, cap;
	unsigned int len; /* samples a block at most */
	unsigned int rd, count;
	uint32_t dropped;
	int32_t mean;
	uint64_t samples; /* put so far, dropped ones too */
	int64_t lag[CLOCK_BLOCKS]; /* each recent block's read time less its place in the stream */
	unsigned int lags;
	bool ended;
	int why;
	uint64_t blocks[];
};

static size_t block_size(unsigned int len) {
	return (offsetof(struct block, pcm) + len * sizeof(int16_t) + 7u) & ~(size_t)7;
}

static struct block *block_at(struct audiod_capture *c, unsigned int i) {
	return (struct block *)(void *)((char *)c->blocks + i % c->cap * block_size(c->len));
}

struct audiod_capture *audiod_capture_create(unsigned int rate, unsigned int blocks) {
	const unsigned int len = rate / AUDIOD_CAPTURE_BLOCKS_S;
	if (!len || len > AUDIOD_CAPTURE_BLOCK_MAX || !blocks)
		return NULL;
	struct audiod_capture *c = calloc(1, sizeof(*c) + blocks * block_size(len));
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
	c->len = len;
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

unsigned int audiod_capture_block(const struct audiod_capture *c) {
	return c->len;
}

static void remove_offset(struct audiod_capture *c, int16_t *pcm, size_t n) {
	const int shift = MEAN_SHIFT(c->rate);
	int32_t mean = c->mean;

	for (size_t i = 0; i < n; i++) {
		const int32_t x = pcm[i];
		mean += (x * (1 << MEAN_BITS) - mean) >> shift;
		const int32_t y = x - (mean >> MEAN_BITS);
		pcm[i] = (int16_t)(y > INT16_MAX ? INT16_MAX : y < INT16_MIN ? INT16_MIN : y);
	}
	c->mean = mean;
}

void audiod_capture_put(struct audiod_capture *c, const int16_t *pcm, size_t n, uint64_t t_us) {
	if (n > c->len)
		n = c->len;
	pthread_mutex_lock(&c->mu);
	/* A block is read some time after it is ready, never before: the least lag of the recent
	   blocks is the stream's clock and a block's time is its place on it, so late reads leave
	   no steps in the times, a dropped block leaves its own length and one lost before it came
	   here shows once the blocks read before the loss have left the window. */
	c->samples += n;
	int64_t end = (int64_t)(c->samples * 1000000u / c->rate);
	c->lag[c->lags++ % CLOCK_BLOCKS] = (int64_t)t_us - end;
	int64_t lag = c->lag[0];
	for (unsigned i = 1; i < CLOCK_BLOCKS && i < c->lags; i++)
		lag = c->lag[i] < lag ? c->lag[i] : lag;
	if (c->ended || c->count == c->cap) {
		c->dropped++;
	} else {
		struct block *b = block_at(c, c->rd + c->count);
		b->t_us = (uint64_t)(end + lag);
		b->n = (uint16_t)n;
		memcpy(b->pcm, pcm, n * sizeof(*pcm));
		remove_offset(c, b->pcm, n);
		c->count++;
		pthread_cond_broadcast(&c->cv);
	}
	pthread_mutex_unlock(&c->mu);
}

void audiod_capture_end(struct audiod_capture *c, int why) {
	pthread_mutex_lock(&c->mu);
	if (!c->ended) {
		c->ended = true;
		c->why = why ? why : -EPIPE;
	}
	pthread_cond_broadcast(&c->cv);
	pthread_mutex_unlock(&c->mu);
}

bool audiod_capture_alone(struct audiod_capture *c) {
	pthread_mutex_lock(&c->mu);
	bool alone = c->refs == 1;
	pthread_mutex_unlock(&c->mu);
	return alone;
}

bool audiod_capture_shutdown(struct audiod_capture *c) {
	pthread_mutex_lock(&c->mu);
	bool off = c->ended && c->why == -ESHUTDOWN;
	pthread_mutex_unlock(&c->mu);
	return off;
}

bool audiod_capture_ended(struct audiod_capture *c) {
	pthread_mutex_lock(&c->mu);
	bool ended = c->ended;
	pthread_mutex_unlock(&c->mu);
	return ended;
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
		if (c->count) {
			struct block *b = block_at(c, c->rd);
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
		else if (pthread_cond_timedwait(&c->cv, &c->mu, &until) == ETIMEDOUT && !c->count &&
		         !c->ended)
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

#define MONITOR_SIZE 32000
static struct {
	pthread_mutex_t lock;
	atomic_int mode;
	int16_t *ring;
	unsigned phase, rd, used;
} monitor = {.lock = PTHREAD_MUTEX_INITIALIZER};

int audiod_monitor_start(bool mix) {
	pthread_mutex_lock(&monitor.lock);
	int err = 0;
	if (monitor.mode)
		err = -EBUSY;
	else {
		if (!mix)
			monitor.ring = malloc(MONITOR_SIZE * sizeof(int16_t));
		if (!mix && !monitor.ring)
			err = -ENOMEM;
		else {
			monitor.phase = monitor.rd = monitor.used = 0;
			monitor.mode = mix ? 2 : 1;
		}
	}
	pthread_mutex_unlock(&monitor.lock);
	return err;
}
void audiod_monitor_stop(void) {
	pthread_mutex_lock(&monitor.lock);
	monitor.mode = 0;
	free(monitor.ring);
	monitor.ring = NULL;
	monitor.used = 0;
	pthread_mutex_unlock(&monitor.lock);
}
bool audiod_monitor_active(void) {
	return monitor.mode != 0;
}
bool audiod_monitor_mix(void) {
	return monitor.mode == 2;
}

void audiod_monitor_put(const int16_t *pcm, size_t frames, unsigned rate) {
	if (monitor.mode != 1 || !rate)
		return;
	pthread_mutex_lock(&monitor.lock);
	for (size_t i = 0; monitor.ring && i < frames; i++) {
		monitor.phase += 16000;
		while (monitor.phase >= rate) {
			monitor.phase -= rate;
			if (monitor.used < MONITOR_SIZE) {
				monitor.ring[(monitor.rd + monitor.used++) % MONITOR_SIZE] =
				        (int16_t)(((int)pcm[2 * i] + pcm[2 * i + 1]) / 2);
			}
		}
	}
	pthread_mutex_unlock(&monitor.lock);
}
size_t audiod_monitor_get(int16_t *pcm, size_t n) {
	pthread_mutex_lock(&monitor.lock);
	if (n > monitor.used)
		n = monitor.used;
	for (size_t i = 0; i < n; i++) {
		pcm[i] = monitor.ring[monitor.rd];
		monitor.rd = (monitor.rd + 1) % MONITOR_SIZE;
	}
	monitor.used -= n;
	pthread_mutex_unlock(&monitor.lock);
	return n;
}
