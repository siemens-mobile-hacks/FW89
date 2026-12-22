/* SPDX-License-Identifier: MIT */
/* The threads of apps from modules (sdk/src/threads.c): known until they end, however they end. */
#include <semaphore.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#include "check.h"
#include "module.h"

static sem_t go;

static void *detached(void *arg) {
	sem_wait(&go);
	return arg;
}

static void *exits(void *arg) {
	sem_wait(&go);
	module_thread_exit(arg);
	return NULL;
}

static bool gone(uintptr_t at) {
	for (int i = 0; i < 2000 && module_thread_in(at, at + 1); i++)
		usleep(1000);
	return !module_thread_in(at, at + 1);
}

int main(void) {
	pthread_t t, u;
	uintptr_t a = (uintptr_t)detached, b = (uintptr_t)exits;
	sem_init(&go, 0, 0);
	CHECK(!module_thread_in(0, UINTPTR_MAX));

	/* The app lets go of a thread and closes: its code is in use until the thread returns. */
	CHECK_INT(module_thread_create(&t, NULL, detached, NULL), 0);
	pthread_detach(t);
	CHECK(module_thread_in(a, a + 1) == a);
	CHECK(module_thread_in(0, UINTPTR_MAX) == a);
	CHECK(!module_thread_in(a + 1, a + 2));
	sem_post(&go);
	CHECK(gone(a));

	/* A thread that calls pthread_exit, and its value for pthread_join. */
	int x;
	void *value = NULL;
	CHECK_INT(module_thread_create(&u, NULL, exits, &x), 0);
	CHECK(module_thread_in(b, b + 1) == b);
	sem_post(&go);
	CHECK_INT(pthread_join(u, &value), 0);
	CHECK(value == &x);
	CHECK(!module_thread_in(0, UINTPTR_MAX));
	CHECK_INT(module_thread_create(&u, NULL, detached, &x), 0);
	sem_post(&go);
	CHECK_INT(pthread_join(u, &value), 0);
	CHECK(value == &x && !module_thread_in(0, UINTPTR_MAX));
	return check_result("test_threads");
}
