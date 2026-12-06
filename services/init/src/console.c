/* SPDX-License-Identifier: MIT */
/*
 * The serial console's debug commands, one per line, all starting with "fw89":
 *
 *   fw89 key-log       prints every /dev/keys event until "fw89 key-log off"
 *   fw89 key-log off
 *
 * Serial lines, matched by test/emu/key_log.py:
 *   key-log: on t=<ms> slider=<levels, hex>
 *   KEY <ms> <press|release|long> <key> <role>
 *   KEY <ms> repeat <key> <role> <count>
 *   KEY <ms> slider <levels, hex>
 *   key-log: off
 *   fw89: <error>
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <platform/input.h>

#include "console.h"

#define LINE_MAX_LEN 80
#define POLL_MS      200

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
			printf("KEY %" PRIu32 " slider %02x\n", ms, ev->value);
			break;
		case INPUT_REPEAT:
			printf("KEY %" PRIu32 " repeat %s %s %u\n", ms, input_key_name(ev->key),
			        input_role_name(ev->role), ev->value);
			break;
		default:
			printf("KEY %" PRIu32 " %s %s %s\n", ms, input_type_name(ev->type),
			        input_key_name(ev->key), input_role_name(ev->role));
			break;
	}
}

static void *key_log(void *arg) {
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

static void key_log_start(void) {
	pthread_t thread;

	if (atomic_load(&key_log_running)) {
		printf("fw89: key-log is on already\n");
		return;
	}
	int fd = open("/dev/keys", O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		printf("fw89: /dev/keys: %d\n", errno);
		return;
	}
	printf("key-log: on t=%" PRIu32 " slider=%02x\n", now_ms(), input_slider_levels());
	fflush(stdout);
	atomic_store(&key_log_on, true);
	atomic_store(&key_log_running, true);
	int ret = pthread_create(&thread, NULL, key_log, (void *)(intptr_t)fd);
	if (ret != 0) {
		printf("fw89: key-log thread: %d\n", ret);
		atomic_store(&key_log_running, false);
		close(fd);
		return;
	}
	pthread_detach(thread);
}

static void command(char *line) {
	char *words[3] = {0};
	int n = 0;

	for (char *save, *w = strtok_r(line, " \t", &save); w && n < 3;
	        w = strtok_r(NULL, " \t", &save))
		words[n++] = w;
	if (n == 0 || strcmp(words[0], "fw89") != 0)
		return;
	if (n >= 2 && strcmp(words[1], "key-log") == 0) {
		if (n == 2)
			key_log_start();
		else if (strcmp(words[2], "off") == 0)
			atomic_store(&key_log_on, false);
		else
			printf("fw89: key-log [off]\n");
	} else {
		printf("fw89: commands: key-log [off]\n");
	}
	fflush(stdout);
}

static void *console(void *arg) {
	char line[LINE_MAX_LEN];
	size_t len = 0;

	(void)arg;
	for (;;) {
		char c;
		ssize_t n = read(STDIN_FILENO, &c, 1);
		if (n <= 0) {
			usleep(100000);
			continue;
		}
		if (c == '\r' || c == '\n') {
			line[len] = '\0';
			command(line);
			len = 0;
		} else if (len < sizeof(line) - 1) {
			line[len++] = c;
		}
	}
	return NULL;
}

int console_start(void) {
	pthread_t thread;
	int ret = pthread_create(&thread, NULL, console, NULL);

	if (ret == 0)
		pthread_detach(thread);
	return -ret;
}
