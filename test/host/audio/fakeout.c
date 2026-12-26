/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fakeout.h"

#define FAKEOUT_QUEUE 4 /* blocks */

/* Linked with -Wl,--wrap=fsync: audiod's service saves its settings from the thread that answers
 * the player's clients, and on a loaded host one fsync took up to 2.7 s, which the real-time
 * tests would read as a stalled player. These tools don't test durability (cut.c does). */
int __wrap_fsync(int fd);
int __wrap_fsync(int fd) {
	(void)fd;
	return 0;
}

static int64_t now_ns(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int f_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	struct fakeout *f = ctx;
	int err;

	pthread_mutex_lock(&f->mu);
	err = f->running ? -EBUSY : f->fail_start;
	if (!err) {
		if (f->starts < FAKEOUT_STARTS) {
			f->start_rate[f->starts] = rate;
			f->start_output[f->starts] = output;
			f->start_at[f->starts] = f->n;
		}
		f->starts++;
		f->due = 0;
		f->running = true;
		f->rate = rate;
		f->output = output;
		f->step = step;
	}
	pthread_mutex_unlock(&f->mu);
	return err;
}

static size_t f_block(void *ctx) {
	return ((struct fakeout *)ctx)->block;
}

static int f_write(void *ctx, const int16_t *s, size_t n) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	if (f->fail_write) {
		int err = f->fail_write;
		f->fail_write = 0;
		pthread_mutex_unlock(&f->mu);
		return err;
	}
	if (f->limited) {
		size_t frames = n / 2;

		while (f->limited && !f->budget)
			pthread_cond_wait(&f->clock_cv, &f->mu);
		if (f->limited)
			f->budget -= frames < f->budget ? frames : f->budget;
	}
	while (f->depth && f->heard != SIZE_MAX && (f->n + n) / 2 > f->heard + f->depth) {
		if (!f->waiting) {
			f->waiting = true;
			f->waits++;
		}
		pthread_cond_wait(&f->clock_cv, &f->mu);
	}
	f->waiting = false;
	if (f->n + n > f->cap) {
		size_t cap = f->cap ? f->cap * 2 : 1u << 16;
		int16_t *b;

		while (cap < f->n + n)
			cap *= 2;
		b = realloc(f->buf, cap * sizeof(*b));
		if (!b) {
			pthread_mutex_unlock(&f->mu);
			return -ENOMEM;
		}
		f->buf = b;
		f->cap = cap;
	}
	memcpy(f->buf + f->n, s, n * sizeof(*s));
	f->n += n;
	int64_t wake = 0;

	/* A DAC with a fixed clock behind a queue of FAKEOUT_QUEUE blocks (platform/dsp/pcm.c): a
	 * write returns when there is room again, so a writer delayed by a loaded host doesn't slow
	 * the playback down unless the queue runs dry. */
	if (f->realtime && f->rate) {
		int64_t now = now_ns(), ns = (int64_t)((uint64_t)n / 2 * 1000000000u / f->rate);

		if (f->due < now)
			f->due = now;
		f->due += ns;
		wake = f->due - (FAKEOUT_QUEUE - 1) * ns;
	}
	pthread_mutex_unlock(&f->mu);
	if (wake) {
		struct timespec ts = {(time_t)(wake / 1000000000), (long)(wake % 1000000000)};

		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
			;
	}
	return 0;
}

static int f_volume(void *ctx, unsigned int step) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	f->step = step;
	f->volumes++;
	pthread_mutex_unlock(&f->mu);
	return 0;
}

static int f_stop(void *ctx) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	f->running = false;
	f->stops++;
	pthread_mutex_unlock(&f->mu);
	return 0;
}

/* A made-up instrument table: every program and drum key on one zone. */
static uint16_t bank_table[MIDI_BANK_INDEX + MIDI_ZONE_WORDS];

static int f_midi_bank(void *ctx, struct midi_bank *bank) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	f->bank_calls++;
	while (f->bank_hold)
		pthread_cond_wait(&f->bank_cv, &f->mu);
	pthread_mutex_unlock(&f->mu);
	if (f->no_bank)
		return -ENOENT;
	for (unsigned int i = 0; i < MIDI_BANK_INDEX; i += 6)
		bank_table[i] = MIDI_BANK_INDEX;
	bank_table[MIDI_BANK_INDEX] = 0x7F00;
	bank_table[MIDI_BANK_INDEX + 1] = 0x0001;
	*bank = (struct midi_bank){0};
	bank->table = bank_table;
	bank->words = sizeof(bank_table) / sizeof(bank_table[0]);
	return 0;
}

static void midi_frame(struct fakeout *f, const uint16_t *frame) {
	f->midi_frames++;
	for (unsigned int k = 0; k < MIDI_LANES; k++)
		if (frame[k * MIDI_LANE_WORDS] != MIDI_LANE_EMPTY)
			f->midi_records++;
}

static int f_midi_start(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame) {
	struct fakeout *f = ctx;
	int err;

	pthread_mutex_lock(&f->mu);
	err = f->fail_start;
	if (!err) {
		f->midi_starts++;
		f->midi_running = true;
		f->output = output;
		f->step = step;
		midi_frame(f, frame);
	}
	pthread_mutex_unlock(&f->mu);
	return err;
}

static int f_midi_write(void *ctx, const uint16_t *frame) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	midi_frame(f, frame);
	pthread_mutex_unlock(&f->mu);
	if (f->realtime) {
		struct timespec ts = {0, MIDI_FRAME_US * 1000L};

		nanosleep(&ts, NULL);
	}
	return 0;
}

static int f_midi_stop(void *ctx) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	f->midi_running = false;
	f->midi_stops++;
	pthread_mutex_unlock(&f->mu);
	return 0;
}

const struct player_out_ops fakeout_ops = {
        .start = f_start,
        .block = f_block,
        .write = f_write,
        .volume = f_volume,
        .stop = f_stop,
        .midi_bank = f_midi_bank,
        .midi_start = f_midi_start,
        .midi_write = f_midi_write,
        .midi_stop = f_midi_stop,
};

#define KEEP_BLOCKS 2 /* platform/dsp/pcm.c */

static size_t f_queued(void *ctx) {
	struct fakeout *f = ctx;

	pthread_mutex_lock(&f->mu);
	size_t n = f->depth && f->n / 2 > f->heard ? f->n - 2 * f->heard : 0;
	pthread_mutex_unlock(&f->mu);
	return n;
}

static size_t f_take_back(void *ctx, size_t max) {
	struct fakeout *f = ctx;
	size_t got = 0;

	pthread_mutex_lock(&f->mu);
	while (f->depth && f->heard != SIZE_MAX && got + f->block <= max &&
	        f->n >= 2 * f->heard + (KEEP_BLOCKS + 1) * f->block) {
		f->n -= f->block;
		got += f->block;
	}
	pthread_mutex_unlock(&f->mu);
	return got;
}

void fakeout_queue_ops(struct player_out_ops *ops) {
	ops->queued = f_queued;
	ops->take_back = f_take_back;
	ops->back_max = 32 * 640;
}

void fakeout_hear(struct fakeout *f, size_t frames) {
	pthread_mutex_lock(&f->mu);
	f->heard = frames;
	pthread_cond_broadcast(&f->clock_cv);
	pthread_mutex_unlock(&f->mu);
}

static bool settled(struct fakeout *f, unsigned int waits) {
	for (int i = 0; i < 60000; i++) {
		pthread_mutex_lock(&f->mu);
		bool done = f->starts == f->stops || (f->waiting && f->waits != waits);
		pthread_mutex_unlock(&f->mu);
		if (done)
			return true;
		nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
	}
	return false;
}

void fakeout_step(struct fakeout *f) {
	if (!f->depth || f->heard == SIZE_MAX || !settled(f, 0))
		return;
	pthread_mutex_lock(&f->mu);
	unsigned int waits = f->waits;
	f->heard += f->block / 2;
	pthread_cond_broadcast(&f->clock_cv);
	pthread_mutex_unlock(&f->mu);
	settled(f, waits);
}

void fakeout_init(struct fakeout *f, size_t block, bool realtime) {
	memset(f, 0, sizeof(*f));
	pthread_mutex_init(&f->mu, NULL);
	pthread_cond_init(&f->bank_cv, NULL);
	pthread_cond_init(&f->clock_cv, NULL);
	f->block = block;
	f->realtime = realtime;
}

void fakeout_limit(struct fakeout *f, size_t frames) {
	pthread_mutex_lock(&f->mu);
	f->limited = true;
	f->budget = frames;
	pthread_mutex_unlock(&f->mu);
}

void fakeout_grant(struct fakeout *f, size_t frames) {
	pthread_mutex_lock(&f->mu);
	f->budget += frames;
	pthread_cond_broadcast(&f->clock_cv);
	pthread_mutex_unlock(&f->mu);
}

void fakeout_unlimit(struct fakeout *f) {
	pthread_mutex_lock(&f->mu);
	f->limited = false;
	pthread_cond_broadcast(&f->clock_cv);
	pthread_mutex_unlock(&f->mu);
}

void fakeout_release_bank(struct fakeout *f) {
	pthread_mutex_lock(&f->mu);
	f->bank_hold = false;
	pthread_cond_broadcast(&f->bank_cv);
	pthread_mutex_unlock(&f->mu);
}

void fakeout_free(struct fakeout *f) {
	free(f->buf);
	pthread_mutex_destroy(&f->mu);
	pthread_cond_destroy(&f->bank_cv);
	pthread_cond_destroy(&f->clock_cv);
	memset(f, 0, sizeof(*f));
}

size_t fakeout_take(struct fakeout *f, int16_t **out) {
	size_t n;

	pthread_mutex_lock(&f->mu);
	n = f->n;
	*out = malloc((n ? n : 1) * sizeof(int16_t));
	if (*out && n)
		memcpy(*out, f->buf, n * sizeof(int16_t));
	pthread_mutex_unlock(&f->mu);
	return n;
}

static void le16(uint8_t *p, unsigned int v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void le32(uint8_t *p, uint32_t v) {
	le16(p, v & 0xFFFF);
	le16(p + 2, v >> 16);
}

int wav_write(const char *path, const int16_t *s, size_t frames, unsigned int channels,
        unsigned int rate) {
	uint8_t h[44];
	uint32_t data = (uint32_t)(frames * channels * 2);
	FILE *fp = fopen(path, "wb");
	int ok;

	if (!fp)
		return -errno;
	memcpy(h, "RIFF", 4);
	le32(h + 4, 36 + data);
	memcpy(h + 8, "WAVEfmt ", 8);
	le32(h + 16, 16);
	le16(h + 20, 1);
	le16(h + 22, channels);
	le32(h + 24, rate);
	le32(h + 28, rate * channels * 2);
	le16(h + 32, channels * 2);
	le16(h + 34, 16);
	memcpy(h + 36, "data", 4);
	le32(h + 40, data);
	ok = fwrite(h, 1, 44, fp) == 44;
	for (size_t i = 0; ok && i < frames * channels; i++) {
		uint8_t b[2];

		le16(b, (uint16_t)s[i]);
		ok = fwrite(b, 1, 2, fp) == 2;
	}
	if (fclose(fp) != 0)
		ok = 0;
	return ok ? 0 : -EIO;
}
