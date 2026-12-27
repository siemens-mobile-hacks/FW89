/* SPDX-License-Identifier: MIT */
/* The BlueMoon's start (services/bluetooth/src/bluemoon.c) against a controller played here: the
 * stocks' commands in their order, and each answer that can go wrong. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bluemoon.h"

static struct platform_bluemoon config;
static uint8_t queue[512];
static size_t head, tail;
static uint64_t ms;
static unsigned baud, commands, version, subversion;
static char seen[1024];
static bool stopping_now;
static uint64_t last_command;

/* What the played controller does wrong at command number `at`, 0: nothing. */
static struct {
	unsigned at;
	enum { SILENT, REFUSE, NO_EVENT, OTHER, FAILED_EVENT, STOP } how;
} wrong;

int __wrap_clock_gettime(clockid_t clock, struct timespec *t);
int __wrap_clock_gettime(clockid_t clock, struct timespec *t) {
	(void)clock;
	*t = (struct timespec){(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
	return 0;
}
int __wrap_nanosleep(const struct timespec *t, struct timespec *left);
int __wrap_nanosleep(const struct timespec *t, struct timespec *left) {
	(void)left;
	ms += (uint64_t)t->tv_sec * 1000 + (uint64_t)t->tv_nsec / 1000000;
	return 0;
}

static bool stop(void) { return stopping_now; }

static void send(const uint8_t *p, size_t n) {
	assert(tail + n <= sizeof(queue));
	memcpy(queue + tail, p, n);
	tail += n;
}
#define EVENT(...) send((const uint8_t[]){4, __VA_ARGS__}, sizeof((const uint8_t[]){4, __VA_ARGS__}))

int platform_bt_set_baud(uint32_t rate) {
	assert(head == tail); /* nothing on the way at the old rate */
	baud = rate;
	if (config.uart[0]) /* the event at the new rate */
		EVENT(0xff, 2, 0x12, wrong.how == FAILED_EVENT && wrong.at == commands);
	return 0;
}
void platform_bt_wait(size_t count, unsigned timeout) { (void)count; ms += timeout; }
int platform_bt_read(uint8_t *p, size_t size) {
	size_t n = tail - head < size ? tail - head : size;
	memcpy(p, queue + head, n);
	head += n;
	return (int)n;
}

int platform_bt_write(const uint8_t *p, size_t size) {
	unsigned op = p[1] | p[2] << 8;
	assert(p[0] == 1 && size == 4u + p[3]);
	commands++;
	last_command = ms;
	size_t n = strlen(seen);
	n += (size_t)snprintf(seen + n, sizeof(seen) - n, "%s%04x", n ? " " : "", op);
	if (op != 0xfc1e && op != 0xfc1f)
		for (size_t i = 4; i < size; i++)
			n += (size_t)snprintf(seen + n, sizeof(seen) - n, "%s%02x", i == 4 ? ":" : "", p[i]);
	const bool here = wrong.at == commands;
	if (here && wrong.how == STOP)
		stopping_now = true;
	if (here && (wrong.how == SILENT || wrong.how == STOP))
		return 0;
	if (here && wrong.how == OTHER) {
		EVENT(0x0e, 4, 1, 3, 0x0c, 0);
		return 0;
	}
	const uint8_t status = here && wrong.how == REFUSE ? 1 : 0;
	if (op == 0xfc1e || op == 0xfc1f) {
		assert(!memcmp(p + 4, op == 0xfc1e ? config.uart : config.radio, p[3]));
		EVENT(0x0f, 4, status, 1, p[1], p[2]);
		if (op == 0xfc1f && !status && !(here && wrong.how == NO_EVENT))
			EVENT(0xff, 2, 0x19, here && wrong.how == FAILED_EVENT);
	} else if (op == 0xfc8d && p[4] == 0x42) {
		EVENT(0x0e, 8, 1, p[1], p[2], status, p[4], p[5], p[6], p[5] == 0xeb ? version >> 8 : version & 255);
	} else if (op == 0x1001) {
		EVENT(0x0e, 12, 1, p[1], p[2], status, 2, 0, 0, 2, 9, 0, subversion & 255, subversion >> 8);
	} else {
		EVENT(0x0e, 4, 1, p[1], p[2], status);
		if (op == 0xfc11 && p[5] == 1 && !status && !(here && wrong.how == NO_EVENT))
			EVENT(0xff, 1, 0);
	}
	return 0;
}

static int start(unsigned at, int how, struct bluemoon *out) {
	head = tail = 0;
	commands = 0;
	baud = 115200;
	seen[0] = 0;
	stopping_now = false;
	wrong.at = at;
	wrong.how = how;
	EVENT(0xff, 2, 5, 0);
	return bluemoon_start(&config, stop, out);
}

#define START "fc11:0100 fc8d:42eb8000 fc8d:42ec8000 fc1e fc1f "

int main(void) {
	struct bluemoon out;
	version = subversion = 0x739;
	config.baud = 460800;
	for (unsigned i = 0; i < sizeof(config.uart); i++)
		config.uart[i] = (uint8_t)(i + 1);
	for (unsigned i = 0; i < sizeof(config.radio); i++)
		config.radio[i] = (uint8_t)(i + 0x40);

	assert(start(0, SILENT, &out) == 0);
	assert(!strcmp(seen, START "fc89:1a0122 fc11:0001"));
	assert(out.version == 0x739 && out.baud == 460800 && baud == 460800);
	assert(ms - last_command >= 600 && ms - last_command <= 640); /* the stock's pause before the reset */

	version = 0x750; /* a ROM without the fault the register is for */
	assert(start(0, SILENT, &out) == 0 && !strcmp(seen, START "fc11:0001"));
	version = 0x512;
	assert(start(0, SILENT, &out) == -ENOTSUP && !out.version);
	version = 0x739;

	/* No greeting, within the stock's 300 ms. */
	head = tail = 0;
	uint64_t since = ms;
	assert(bluemoon_start(&config, stop, &out) == -ETIMEDOUT && ms - since >= 300 && ms - since <= 320);
	/* Bytes that are no event. */
	send((const uint8_t[]){0, 0, 0}, 3);
	assert(bluemoon_start(&config, stop, &out) == -EPROTO);

	for (unsigned at = 1; at <= 7; at++) {
		assert(start(at, SILENT, &out) == -ETIMEDOUT || at == 4);
		assert(start(at, REFUSE, &out) == -EIO && commands == at && !out.version);
		assert(start(at, OTHER, &out) == -EPROTO && commands == at);
		assert(start(at, STOP, &out) == -ECANCELED && commands == at);
	}
	assert(start(4, FAILED_EVENT, &out) == -EIO && commands == 4);
	assert(start(5, FAILED_EVENT, &out) == -EIO && commands == 5);
	assert(start(5, NO_EVENT, &out) == -ETIMEDOUT && commands == 5);
	assert(start(7, NO_EVENT, &out) == -ETIMEDOUT && commands == 7);

	config.radio[8] = 9;
	/* After the HCI Reset: nothing before the controller's own event, which has two forms, then settings
	 * for one version alone, then the voice loop. */
	wrong.at = 0;
	for (unsigned code = 0; code <= 5; code += 5) {
		seen[0] = 0;
		commands = 0;
		head = tail = 0;
		EVENT(0x20, 1, 0);
		EVENT(0xff, 2, code, 0);
		since = ms;
		assert(bluemoon_tune(&config, stop) == 0 && !strcmp(seen, "1001 fc26:000100") && ms == since);
	}
	/* One that doesn't send it is waited for, and used. */
	seen[0] = 0;
	since = ms;
	assert(bluemoon_tune(&config, stop) == 0 && !strcmp(seen, "1001 fc26:000100"));
	assert(ms - since >= 900 && ms - since <= 920);
	/* The other five stocks' two commands, in a manufacturer mode of their own. */
	config.fc22 = true;
	seen[0] = 0;
	EVENT(0xff, 2, 0, 0);
	assert(bluemoon_tune(&config, stop) == 0);
	assert(!strcmp(seen, "fc11:0100 fc22:00 fc24 fc11:0001 1001 fc26:000100"));
	config.fc22 = false;
	subversion = 0x750;
	seen[0] = 0;
	EVENT(0xff, 2, 0, 0);
	assert(bluemoon_tune(&config, stop) == 0);
	assert(!strcmp(seen, "1001 fc11:0100 fc89:1f000c fc89:1a005b fc89:1b00f6 fc89:1c00fc fc89:1d0001 fc89:1e0001 "
	                     "fc11:0001 fc11:0100 fc8d:82ef801c fc11:0000 fc26:000100"));
	/* A controller that refuses one of them still works. */
	commands = 0;
	wrong.at = 3;
	wrong.how = REFUSE;
	head = tail = 0;
	assert(bluemoon_tune(&config, stop) == 0 && commands == 13);
	puts("PASS BlueMoon start");
	return 0;
}
