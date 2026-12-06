/* SPDX-License-Identifier: MIT */
/*
 * fw89 key-log [off]: prints every /dev/keys event from a thread of its own, so the debug
 * command loop keeps reading, until "fw89 key-log off".
 *
 * Serial lines, matched by test/emu/key_log.py:
 *   key-log: on t=<ms> slider=<levels, hex>
 *   key-log: <ms> <press|release|long> <key> <role>
 *   key-log: <ms> repeat <key> <role> <count>
 *   key-log: <ms> slider <levels, hex>
 *   key-log: off
 *   key-log: FAIL <step> <errno>
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <platform/input.h>

#include "debug_cmd.h"

#define POLL_MS 200

static atomic_bool key_log_on;
static atomic_bool key_log_running;

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static void print_event(const struct input_event *ev) {
	uint32_t ms = (uint32_t)(ev->time_us / 1000u);

	switch (ev->type) {
		case INPUT_SLIDER:
			printf("key-log: %" PRIu32 " slider %02x\n", ms, ev->value);
			break;
		case INPUT_REPEAT:
			printf("key-log: %" PRIu32 " repeat %s %s %u\n", ms, input_key_name(ev->key),
			        input_role_name(ev->role), ev->value);
			break;
		default:
			printf("key-log: %" PRIu32 " %s %s %s\n", ms, input_type_name(ev->type),
			        input_key_name(ev->key), input_role_name(ev->role));
			break;
	}
}

static void *key_log_thread(void *arg) {
	int fd = (int)(intptr_t)arg;
	struct input_event ev[4];

	while (atomic_load(&key_log_on)) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, POLL_MS) <= 0)
			continue;
		ssize_t n = read(fd, ev, sizeof(ev));
		for (ssize_t i = 0; i < n / (ssize_t)sizeof(ev[0]); i++)
			print_event(&ev[i]);
		fflush(stdout);
	}
	close(fd);
	printf("key-log: off\n");
	fflush(stdout);
	atomic_store(&key_log_running, false);
	return NULL;
}

static int key_log_start(void) {
	pthread_t thread;

	if (atomic_load(&key_log_running)) {
		printf("key-log: on already\n");
		return 0;
	}
	int fd = open("/dev/keys", O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		printf("key-log: FAIL open %d\n", errno);
		return -1;
	}
	printf("key-log: on t=%" PRIu32 " slider=%02x\n", now_ms(), input_slider_levels());
	fflush(stdout);
	atomic_store(&key_log_on, true);
	atomic_store(&key_log_running, true);
	int ret = pthread_create(&thread, NULL, key_log_thread, (void *)(intptr_t)fd);
	if (ret != 0) {
		printf("key-log: FAIL thread %d\n", ret);
		atomic_store(&key_log_running, false);
		close(fd);
		return -1;
	}
	pthread_detach(thread);
	return 0;
}

int key_log(int argc, char *argv[]) {
	if (argc == 1)
		return key_log_start();
	if (argc == 2 && strcmp(argv[1], "off") == 0) {
		atomic_store(&key_log_on, false);
		return 0;
	}
	printf("key-log: usage: fw89 key-log [off]\n");
	return -1;
}
