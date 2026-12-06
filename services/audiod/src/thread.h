/* SPDX-License-Identifier: MIT */
/* audiod's threads and their priorities (doc/audiod.md, "Threads"). */
#ifndef FW89_AUDIOD_THREAD_H
#define FW89_AUDIOD_THREAD_H

#include <pthread.h>
#include <stddef.h>

/* NuttX priorities (1..255, the UI and the other services run at the default, 100). Output
 * above the reader above the decoder above the service, all above the UI. */
#define AUDIOD_PRIO_OUTPUT  180
#define AUDIOD_PRIO_READER  170
#define AUDIOD_PRIO_DECODE  160
#define AUDIOD_PRIO_SERVICE 150

#define AUDIOD_STACK_DECODE  16384
#define AUDIOD_STACK_OTHER   4096
#define AUDIOD_STACK_SERVICE 6144 /* settings and two paths on the stack */

/* Starts a thread at prio under SCHED_FIFO with the stack size (0: AUDIOD_STACK_OTHER); where
 * the system refuses the priority (the host tests), at the default one. Returns 0 or an errno. */
int audiod_thread_start(
        pthread_t *t, const char *name, int prio, size_t stack, void *(*fn)(void *), void *arg);

#endif
