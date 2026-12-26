/* SPDX-License-Identifier: MIT */
/*
 * A run asked to end while the javavm library is still being opened (services/java/src: javad.c
 * and vm_library.c): the request reaches the VM once the library is there, and the run after it
 * is not ended by it. The library is a model that runs until it is stopped or asked to exit.
 */
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "java/java.h"
#include "java_internal.h"
#include "../lib/check.h"

int javad_start(void);
int javad_stop(void);

static atomic_bool stopped, exiting;
static uint32_t ms;
static sem_t opening, may_open, may_start;
static atomic_bool runs; /* the threads made from now on are the runs' */

static void sleep_ms(long n) {
	struct timespec ts = {n / 1000, (n % 1000) * 1000000L};
	nanosleep(&ts, NULL);
}

static int l_run(struct bus *b, const char *path, const char *main) {
	(void)b, (void)path, (void)main;
	while (!stopped && !exiting)
		sleep_ms(1);
	return stopped ? -EINTR : 0;
}

static void l_stop(void) {
	stopped = true;
}

static void l_shown(bool shown) {
	(void)shown;
}

static atomic_int fronts, front_last;

static void l_event(const struct midp_event *e) {
	if (e->type == MIDP_EV_FRONT) {
		front_last = e->a;
		fronts++;
	}
}

static void l_exit(void) {
	exiting = true;
}

static bool l_asked(void) {
	return exiting;
}

/* Fresh data each time, as the library's. */
static int lib_open(const char *name, const char *const *names, unsigned count, void **at,
        const void **handle) {
	(void)name, (void)names;
	void *fn[] = {l_run, l_stop, l_shown, l_event, l_exit, l_asked, &ms};
	CHECK_INT(count, sizeof(fn) / sizeof(fn[0]));
	stopped = exiting = false;
	sem_post(&opening);
	sem_wait(&may_open);
	memcpy(at, fn, sizeof(fn));
	*handle = &ms;
	return 0;
}

static void lib_close(const void *handle) {
	(void)handle;
}

static const struct java_library_ops ops = {lib_open, lib_close};
const struct java_library_ops *java_library = &ops;

bool java_frame_due(void) {
	return true;
}
void java_frame_announced(void) {
}
void java_frame_reset(void) {
}

int java_frame_prepare(void) {
	return 0;
}

void java_frame_ended(void) {
}

void java_run_jar_set(const char *path) {
	(void)path;
}

bool java_run_path_take(char *out, size_t len) {
	(void)out, (void)len;
	return false;
}

bool java_output_pending(void) {
	return false;
}

int __wrap_access(const char *path, int mode);
int __wrap_access(const char *path, int mode) {
	(void)path, (void)mode;
	return 0; /* the jar and the MIDP classes are there */
}

static void *(*run_thread)(void *);

static void *held_thread(void *arg) {
	sem_wait(&may_start);
	return run_thread(arg);
}

int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
	if (runs) {
		run_thread = fn;
		fn = held_thread;
	}
	return __real_pthread_create(t, a, fn, arg);
}

static struct bus *b;

static int request(int req, const void *data, size_t len, int timeout) {
	struct bus_msg reply;
	int n = bus_call(b, BUS_EP_JAVA, req, data, len, &reply, timeout);
	return n < 0 ? n : reply.h.status;
}

static int state(void) {
	struct bus_msg reply;
	struct java_status st = {0};
	if (bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000) < 0)
		return -1;
	memcpy(&st, reply.data, sizeof(st));
	return (int)st.state;
}

/* A run stopped before its thread asks for the library, or while that is being opened. */
static void early_stop(const char *main, bool before) {
	struct java_req req = {.path = "x.jar"};
	snprintf(req.main, sizeof(req.main), "%s", main);
	CHECK_INT(request(JAVA_REQ_RUN, &req, sizeof(req), 2000), 0);
	if (!before) {
		sem_post(&may_start);
		sem_wait(&opening);
	}
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_STOP, NULL, 0), 0);
	sleep_ms(100); /* javad takes it */
	if (before) {
		sem_post(&may_start);
		sem_wait(&opening);
	}
	sem_post(&may_open);
	bool ended = false;
	for (int i = 0; i < 100 && !ended; i++) {
		sleep_ms(10);
		ended = stopped || exiting;
	}
	CHECK(ended);
	CHECK(stopped == (main[0] != 0));
	stopped = true;
	for (int i = 0; i < 100 && state() == JAVA_RUNNING; i++)
		sleep_ms(10);
	CHECK(state() != JAVA_RUNNING);
}

/* A MIDlet covered before its thread asks for the library, or while that is being opened (the event
   waits for it then), is told once it is there. */
static void early_cover(bool before) {
	struct java_req suite = {.path = "x.jar"};
	struct java_shown front = {.shown = 0};
	CHECK_INT(request(JAVA_REQ_RUN, &suite, sizeof(suite), 2000), 0);
	if (!before) {
		sem_post(&may_start);
		sem_wait(&opening);
	}
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &front, sizeof(front)), 0);
	sleep_ms(100); /* javad takes it */
	if (before) {
		sem_post(&may_start);
		sem_wait(&opening);
	}
	sem_post(&may_open);
	for (int i = 0; i < 200 && fronts == 0; i++)
		sleep_ms(10);
	CHECK(fronts == 1 && front_last == 0);
	front.shown = 1;
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &front, sizeof(front)), 0);
	CHECK_INT(request(JAVA_REQ_STOP, NULL, 0, 5000), 0);
	CHECK(fronts == 2 && front_last == 1);
	for (int i = 0; i < 100 && state() == JAVA_RUNNING; i++)
		sleep_ms(10);
	fronts = 0;
}

int main(void) {
	char prefix[24];
	struct java_req req = {.path = "x.jar", .main = "Loop"};

	snprintf(prefix, sizeof(prefix), "/fw89l%d.", (int)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	sem_init(&opening, 0, 0);
	sem_init(&may_open, 0, 0);
	sem_init(&may_start, 0, 0);
	CHECK_INT(javad_start(), 0);
	runs = true;
	b = bus_open(BUS_EP_TEST0, 0);
	CHECK(b != NULL);
	if (!b)
		return check_result("test_vm_library");
	early_stop("Loop", false);
	early_stop("", false);
	early_stop("Loop", true);
	early_stop("", true);
	early_stop("Loop", true);
	CHECK_INT(fronts, 0);

	early_cover(true);
	early_cover(false);

	/* The next run isn't told. */
	CHECK_INT(request(JAVA_REQ_RUN, &req, sizeof(req), 2000), 0);
	sem_post(&may_start);
	sem_wait(&opening);
	sem_post(&may_open);
	sleep_ms(100);
	CHECK_INT(state(), JAVA_RUNNING);
	CHECK(!stopped && !exiting);
	CHECK_INT(fronts, 0);
	CHECK_INT(request(JAVA_REQ_STOP, NULL, 0, 5000), 0);
	bus_close(b);
	CHECK_INT(javad_stop(), 0);
	return check_result("test_vm_library");
}
