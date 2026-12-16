/* SPDX-License-Identifier: MIT */
/* audiod's threads and their priorities (doc/audiod.md, "Threads"). */
#ifndef FW89_AUDIOD_THREAD_H
#define FW89_AUDIOD_THREAD_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Elapsed thread and feed times use unsigned differences across wrap. */
static inline uint32_t audiod_now_us(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

/* NuttX priorities (1..255, the UI and the other services run at the default, 100). Output
 * above the reader above the decoder above the service, all above the UI. While the PCM ring
 * holds enough, the decoder drops to AUDIOD_PRIO_FILL: below the UI and mediad (90), above Java's
 * VM (50). The MIDI bank search runs once, below all but the VM, which may be waiting for it. */
#define AUDIOD_PRIO_OUTPUT  180
#define AUDIOD_PRIO_READER  170
#define AUDIOD_PRIO_DECODE  160
#define AUDIOD_PRIO_SERVICE 150
#define AUDIOD_PRIO_FILL    80
#define AUDIOD_PRIO_BANK    60

/* The decoders need up to 8 KB (Tremor's setup, doc/audiod-decoders.md): the decode thread and
 * the service thread, which opens and seeks tracks, get 16 KB. The reader runs the file systems. */
#define AUDIOD_STACK_DECODE  16384
#define AUDIOD_STACK_SERVICE 16384
#define AUDIOD_STACK_READER  8192
#define AUDIOD_STACK_OTHER   4096

/* Starts a thread at prio under SCHED_FIFO with the stack size (0: AUDIOD_STACK_OTHER); where
 * the system refuses the priority (the host tests), at the default one. Returns 0 or an errno. */
int audiod_thread_start(
        pthread_t *t, const char *name, int prio, size_t stack, void *(*fn)(void *), void *arg);

#endif
