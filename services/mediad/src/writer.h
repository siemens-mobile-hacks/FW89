/* SPDX-License-Identifier: MIT */
/*
 * Keeps the newest contents of something small in two files, written in turn and in place, on a
 * thread of its own below the service. On a full volume every change of a file or of its name takes
 * seconds: lib/safefile's removal and rename would come after a switch-off gave up waiting, and
 * whoever asks the service something would wait for them. The contents tell the newer file and a
 * damaged one (a cut in the write) by themselves.
 */
#ifndef FW89_MEDIAD_WRITER_H
#define FW89_MEDIAD_WRITER_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

struct md_writer {
	pthread_mutex_t mu;
	pthread_t thread;
	const char *path[2];
	unsigned at; /* the one to write next: the older or damaged one */
	void *next; /* the contents to write next: only the newest are kept */
	size_t next_n;
	bool running; /* until its last write is done */
	bool joinable;
	bool failed; /* the last write */
};

/* The paths are the caller's strings. */
void md_writer_init(struct md_writer *w, const char *path, const char *path2);
/* Takes ownership of data from md_malloc(). Falls back to a synchronous write if the
 * worker cannot start. md_writer_wait() reports the result in either case. */
void md_writer_put(struct md_writer *w, void *data, size_t n);
bool md_writer_busy(struct md_writer *w);
/* Until everything put is written: whether the last write went well. */
bool md_writer_wait(struct md_writer *w);

#endif
