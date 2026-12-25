/* SPDX-License-Identifier: MIT */
/*
 * Replaces one small file (lib/safefile) on a thread of its own, below the service: on a full
 * volume that takes seconds, and whoever asks the service something would wait for them.
 */
#ifndef FW89_MEDIAD_WRITER_H
#define FW89_MEDIAD_WRITER_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

struct md_writer {
	pthread_mutex_t mu;
	pthread_t thread;
	const char *path;
	void *next; /* the contents to write next: only the newest are kept */
	size_t next_n;
	bool running; /* until its last write is done */
	bool joinable;
	bool failed; /* the last write */
};

/* path is the caller's string. */
void md_writer_init(struct md_writer *w, const char *path);
/* Takes data, of md_malloc(), over. false: no thread could be started, and it was written or
 * failed here. */
bool md_writer_put(struct md_writer *w, void *data, size_t n);
bool md_writer_busy(struct md_writer *w);
/* Until everything put is written: whether the last write went well. */
bool md_writer_wait(struct md_writer *w);

#endif
