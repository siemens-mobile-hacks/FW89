/* SPDX-License-Identifier: MIT */
/*
 * A capture: the microphone's sound, which audiod writes and a client reads (AUDIOD_REQ_CAPTURE,
 * doc/audiod.md "Capture"). Blocks of 16-bit mono PCM, each with the time (CLOCK_MONOTONIC, µs)
 * the phone saw it, so a client can line the sound up with other captured media and find a lost
 * block. The ring is in one address space and reference-counted like a feed (audiod/feed.h): the
 * creator holds one reference and audiod one while it captures. When the reader falls behind, new
 * blocks are dropped and counted; the timestamps show where. Thread-safe.
 */
#ifndef FW89_AUDIOD_CAPTURE_H
#define FW89_AUDIOD_CAPTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIOD_CAPTURE_BLOCKS_S  50  /* blocks a second: 20 ms each */
#define AUDIOD_CAPTURE_BLOCK_MAX 320 /* samples a block at most, at 16 kHz */

struct audiod_capture;

/* Screen recording: stereo output to a bounded mono 16 kHz ring, or
 * decoded media mixed on the microphone clock for a duplex recording. */
int audiod_monitor_start(bool mix);
void audiod_monitor_stop(void);
bool audiod_monitor_active(void);
bool audiod_monitor_mix(void);
void audiod_monitor_put(const int16_t *pcm, size_t frames, unsigned rate);
size_t audiod_monitor_get(int16_t *pcm, size_t n);

/* A capture at rate Hz (at most 16000) holding up to blocks blocks; NULL without memory. The
   caller holds its one reference. */
struct audiod_capture *audiod_capture_create(unsigned int rate, unsigned int blocks);
void audiod_capture_ref(struct audiod_capture *c);
/* Drops a reference; the last one frees the capture. c may be NULL. */
void audiod_capture_unref(struct audiod_capture *c);
unsigned int audiod_capture_rate(const struct audiod_capture *c);
/* The samples of its blocks: 160 at 8 kHz, 320 at 16 kHz. */
unsigned int audiod_capture_block(const struct audiod_capture *c);

/* Writer, audiod: one block (n <= audiod_capture_block() samples) seen at t_us; dropped and
   counted when the ring is full or the capture has ended. The times given to the reader are
   each block's place in the stream on the clock the recent read times set (the least lag of the
   last 160 ms): a read late by a tick or two is no step in them, a dropped block is its length
   and a block lost before audiod read it shows within 160 ms. */
void audiod_capture_put(struct audiod_capture *c, const int16_t *pcm, size_t n, uint64_t t_us);
/* No more blocks: 0 when stopped by request, else why (-EINTR: a call took the audio path;
   another negative errno: the microphone failed). The reader reads the rest first. */
void audiod_capture_end(struct audiod_capture *c, int why);
/* A client that gives up its CAPTURE request ends the capture itself: audiod then stops the
   microphone. */
bool audiod_capture_ended(struct audiod_capture *c);
/* audiod ended it for the switch-off and waits for the reader to let go: no CAPTURE_STOP then. */
bool audiod_capture_shutdown(struct audiod_capture *c);
/* The caller's reference is the last one: its reader has let go of it. */
bool audiod_capture_alone(struct audiod_capture *c);

/*
 * Reader: the next block into pcm (cap samples at least audiod_capture_block()) and its time;
 * waits up to timeout_ms (negative: for ever). Returns the samples, 0 after the timeout, -EPIPE
 * after a requested stop, or the end's error.
 */
long audiod_capture_read(
        struct audiod_capture *c, int16_t *pcm, size_t cap, uint64_t *t_us, int timeout_ms);
/* Blocks dropped because the ring was full. */
uint32_t audiod_capture_dropped(struct audiod_capture *c);

#ifdef __cplusplus
}
#endif

#endif
