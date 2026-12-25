/* SPDX-License-Identifier: MIT */
#include <sched.h>
#include <stdio.h>

#include <safefile/safefile.h>

#include "internal.h"
#include "writer.h"

#define PRIORITY 80 /* the background writers' (services/powerd/src/io.h) */
#ifndef WRITER_STACK /* the host test's frames are larger */
#define WRITER_STACK 12288
#endif

static bool write_out(const char *path, void *data, size_t n) {
	bool ok = safefile_replace(path, data, n) == 0;
	if (!ok)
		printf("mediad: %s not saved\n", path);
	md_free(data);
	return ok;
}

static void *writer_main(void *arg) {
	struct md_writer *w = arg;
	pthread_mutex_lock(&w->mu);
	while (w->next) {
		void *data = w->next;
		size_t n = w->next_n;
		w->next = NULL;
		pthread_mutex_unlock(&w->mu);
		bool ok = write_out(w->path, data, n);
		pthread_mutex_lock(&w->mu);
		w->failed = !ok;
	}
	w->running = false;
	pthread_mutex_unlock(&w->mu);
	return NULL;
}

void md_writer_init(struct md_writer *w, const char *path) {
	pthread_mutex_init(&w->mu, NULL);
	w->path = path;
}

static bool start(struct md_writer *w) {
	pthread_attr_t attr;
	struct sched_param sp = {.sched_priority = PRIORITY};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, WRITER_STACK);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int err = pthread_create(&w->thread, &attr, writer_main, w);
	if (err) { /* a PC refuses the priority */
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		err = pthread_create(&w->thread, &attr, writer_main, w);
	}
	pthread_attr_destroy(&attr);
	return !err;
}

bool md_writer_put(struct md_writer *w, void *data, size_t n) {
	pthread_mutex_lock(&w->mu);
	md_free(w->next);
	w->next = data;
	w->next_n = n;
	bool running = w->running;
	w->running = true;
	pthread_mutex_unlock(&w->mu);
	if (running)
		return true;
	if (w->joinable)
		pthread_join(w->thread, NULL);
	w->joinable = start(w);
	if (!w->joinable)
		writer_main(w);
	return w->joinable;
}

bool md_writer_busy(struct md_writer *w) {
	pthread_mutex_lock(&w->mu);
	bool running = w->running;
	pthread_mutex_unlock(&w->mu);
	return running;
}

bool md_writer_wait(struct md_writer *w) {
	if (w->joinable)
		pthread_join(w->thread, NULL);
	w->joinable = false;
	return !w->failed;
}
