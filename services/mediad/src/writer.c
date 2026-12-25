/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"
#include "writer.h"

#define PRIORITY 80 /* the background writers' (services/powerd/src/io.h) */
#ifndef WRITER_STACK /* the host test's frames are larger */
#define WRITER_STACK 12288
#endif

static int put(const char *path, const char *data, size_t n) {
	int fd = open(path, O_WRONLY | O_CREAT, 0644), err = 0;
	struct stat st;
	if (fd < 0)
		return -errno;
	for (size_t at = 0; at < n && !err;) {
		ssize_t w = write(fd, data + at, n - at);
		if (w > 0)
			at += (size_t)w;
		else if (!w || errno != EINTR)
			err = w ? -errno : -EIO;
	}
	if (!err && (fstat(fd, &st) < 0 || ((size_t)st.st_size != n && ftruncate(fd, (off_t)n) < 0) ||
	                    fsync(fd) < 0))
		err = -errno;
	if (close(fd) < 0 && !err)
		err = -errno;
	return err;
}

static bool write_out(struct md_writer *w, void *data, size_t n) {
	int err = put(w->path[w->at], data, n);
	md_free(data);
	if (err)
		printf("mediad: %s not saved %d\n", w->path[w->at], err);
	else
		w->at ^= 1;
	return !err;
}

static void *writer_main(void *arg) {
	struct md_writer *w = arg;
	pthread_mutex_lock(&w->mu);
	while (w->next) {
		void *data = w->next;
		size_t n = w->next_n;
		w->next = NULL;
		pthread_mutex_unlock(&w->mu);
		bool ok = write_out(w, data, n);
		pthread_mutex_lock(&w->mu);
		w->failed = !ok;
	}
	w->running = false;
	pthread_mutex_unlock(&w->mu);
	return NULL;
}

void md_writer_init(struct md_writer *w, const char *path, const char *path2) {
	pthread_mutex_init(&w->mu, NULL);
	w->path[0] = path;
	w->path[1] = path2;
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
