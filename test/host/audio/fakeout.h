/* SPDX-License-Identifier: MIT */
/* An output for audiod's player on the host: collects what the player writes, optionally at the
 * pace of real playback, and WAV helpers. */
#ifndef FW89_TEST_FAKEOUT_H
#define FW89_TEST_FAKEOUT_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "player.h"

#define FAKEOUT_STARTS 32

struct fakeout {
	pthread_mutex_t mu;
	size_t block;   /* samples per write */
	bool realtime;  /* writes take as long as a DAC with a fixed clock would */
	int64_t due;    /* realtime: CLOCK_MONOTONIC ns when the written samples have played */
	/* The DAC's clock in the test's hands: with `limited`, a write waits until the test has
	 * granted frames (fakeout_grant), so a track can't run out while a loaded host delays the
	 * test's checks. */
	bool limited;
	size_t budget; /* frames the DAC may still play */
	pthread_cond_t clock_cv;
	int fail_start; /* error start() returns, 0 */
	int fail_write; /* error the next write returns, leaving the output open */
	bool running;
	unsigned int rate, output, step;
	unsigned int starts, stops, volumes;
	unsigned int start_rate[FAKEOUT_STARTS], start_output[FAKEOUT_STARTS];
	size_t start_at[FAKEOUT_STARTS]; /* samples collected before each start */
	int16_t *buf;
	size_t n, cap; /* samples */
	/* A deep queue (player_out_ops.take_back): the DAC has taken `heard` frames and moves only with
	 * fakeout_hear() and fakeout_step(), at most `depth` frames wait behind it. 0: none. */
	size_t depth, heard;
	unsigned int waits; /* how often a write has found the queue full */
	bool waiting;
	/* The DSP synth: starts, stops, frames and lanes with a record. */
	bool no_bank, midi_running;
	bool bank_hold; /* the bank search waits for fakeout_release_bank() */
	pthread_cond_t bank_cv;
	unsigned int bank_calls;
	unsigned int midi_starts, midi_stops, midi_frames, midi_records;
};

extern const struct player_out_ops fakeout_ops;

void fakeout_init(struct fakeout *f, size_t block, bool realtime);
void fakeout_free(struct fakeout *f);
/* Copies the samples collected so far; returns the count. */
size_t fakeout_take(struct fakeout *f, int16_t **out);
/* fakeout_ops with the queue. */
void fakeout_queue_ops(struct player_out_ops *ops);
/* Lets the DAC take the frames up to `frames`, SIZE_MAX: all, from now on. */
void fakeout_hear(struct fakeout *f, size_t frames);
/* The DAC takes one more block, as the phone's does within 7 ms of a command. Returns
 * once the output thread has seen that and has filled the queue again, or has stopped the output. */
void fakeout_step(struct fakeout *f);
void fakeout_release_bank(struct fakeout *f);
/* Stops the DAC's clock after `frames` more frames (0: before the next write). */
void fakeout_limit(struct fakeout *f, size_t frames);
void fakeout_grant(struct fakeout *f, size_t frames);
/* Lets the DAC's clock run freely again. */
void fakeout_unlimit(struct fakeout *f);

/* Interleaved s16 WAV. */
int wav_write(const char *path, const int16_t *s, size_t frames, unsigned int channels,
        unsigned int rate);

#endif
