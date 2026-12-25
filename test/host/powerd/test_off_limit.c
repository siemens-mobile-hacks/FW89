/* SPDX-License-Identifier: MIT */
/* The switch-off's time limit (services/powerd/src/off_limit.c): the last step comes in time while
   a file system holds the switch-off, later while something goes on, and only once. */
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <platform/watchdog.h>
#include <powerd/off_limit.h>

#include "io.h"

#define LIMIT_MS 300u

static atomic_int beats, ends;

int powerd_thread(const char *name, int prio, size_t stack, void *(*fn)(void *)) {
	pthread_t thread;
	(void)stack;
	assert(!strcmp(name, "off-limit"));
	assert(prio > POWERD_PRIORITY && prio < 220);
	return pthread_create(&thread, NULL, fn, NULL);
}

bool watchdog_client(int i, const char **name, uint32_t *timeout_ms, uint32_t *longest_ms) {
	(void)name;
	(void)timeout_ms;
	(void)longest_ms;
	return i == 7;
}

void watchdog_beat(int id) {
	assert(id == 7);
	beats++;
}

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static uint32_t started;

static void exit_with_time(void) {
	ends++;
	_exit(now_ms() - started < LIMIT_MS ? 1 : now_ms() - started < 5 * LIMIT_MS ? 0 : 2);
}

static void hung_file_system(void) {
	off_limit_start(LIMIT_MS, exit_with_time);
	for (;;)
		pause();
}

static void work_goes_on(void) {
	off_limit_start(LIMIT_MS, exit_with_time);
	for (int i = 0; i < 20; i++) {
		usleep(50000);
		off_limit_extend();
	}
	started = now_ms();
	for (;;)
		pause();
}

static void finished_in_time(void) {
	off_limit_start(LIMIT_MS, exit_with_time);
	usleep(100000);
	off_limit_last();
	usleep(2 * LIMIT_MS * 1000);
	_exit(beats > 0 && !ends ? 0 : 3);
}

static void *late(void *arg) {
	off_limit_last();
	_exit(4);
	return arg;
}

static sem_t passed;

static void note_pass(void) {
	sem_post(&passed);
	pause();
}

static void finished_too_late(void) {
	pthread_t thread;
	sem_init(&passed, 0, 0);
	off_limit_start(LIMIT_MS, note_pass);
	sem_wait(&passed);
	assert(!pthread_create(&thread, NULL, late, NULL));
	usleep(200000);
	_exit(0);
}

static void run(const char *name, void (*test)(void)) {
	fflush(stdout);
	started = now_ms();
	pid_t pid = fork();
	if (!pid)
		test();
	int status;
	assert(waitpid(pid, &status, 0) == pid);
	printf("%s: %d\n", name, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
	assert(WIFEXITED(status) && !WEXITSTATUS(status));
}

int main(void) {
	run("hung file system", hung_file_system);
	run("work goes on", work_goes_on);
	run("finished in time", finished_in_time);
	run("finished too late", finished_too_late);
	return 0;
}
