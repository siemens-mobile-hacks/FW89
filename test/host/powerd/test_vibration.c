/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <platform/vibra.h>
#include <powerd/powerd.h>

#include "io.h"
#include "vibration.h"

#define JAVA POWERD_VIBRATE_JAVA

static uint64_t now = 1000, next = UINT64_MAX;
static int output, code_error, reading_ms;
static unsigned write_failures, writes;
static bool locked;

int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	assert(id == CLOCK_MONOTONIC);
	ts->tv_sec = (time_t)(now / 1000);
	ts->tv_nsec = (long)(now % 1000) * 1000000;
	return 0;
}

bool power_vibra_init(void) {
	output = 0;
	return true;
}

int power_vibra_code(unsigned strength) {
	now += (uint64_t)reading_ms;
	return code_error ? code_error : (int)strength * 84 / 100;
}

bool power_vibra_write(unsigned code) {
	writes++;
	if (write_failures) {
		write_failures--;
		return false;
	}
	output = (int)code;
	return true;
}

int powerd_thread(const char *name, int prio, size_t stack, void *(*fn)(void *)) {
	(void)name;
	(void)stack;
	assert(prio > POWERD_PRIORITY && fn);
	return 0;
}

/* What the motor did since the last reset(). */
static struct {
	unsigned pulses, on_ms, longest, pulse;
	uint64_t first, last;
} seen;

static void reset(void) {
	seen = (__typeof__(seen)){0};
}

/* The thread's part, called only when it asked to be (or a request woke it), ms by ms. */
static void pass(unsigned ms) {
	while (ms--) {
		if (now % VIBRATION_STEP_MS == 0 && now >= next)
			next = vibration_step(now);
		if (output) {
			if (!seen.pulse)
				seen.pulses++;
			if (!seen.on_ms)
				seen.first = now;
			seen.on_ms++;
			seen.last = now + 1;
			if (++seen.pulse > seen.longest)
				seen.longest = seen.pulse;
		} else {
			seen.pulse = 0;
		}
		now++;
	}
}

static int ask(unsigned sender, int id, int ms) {
	int ret = vibration_request(sender, id, ms, true, locked);
	next = vibration_step(now - now % VIBRATION_STEP_MS);
	return ret;
}

static void settle(void) {
	pass(100);
	assert(!output && next == UINT64_MAX);
	reset();
}

/* A plain pulse is as long as asked, whenever it comes and however long the readings take. */
static void lengths(void) {
	static const int ms[] = {10, 20, 50, 100, 200, 500};
	for (unsigned i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) {
		for (unsigned phase = 0; phase < 10; phase += 3) {
			pass(phase);
			reading_ms = (int)phase * 5;
			uint64_t asked = now + (uint64_t)reading_ms;
			assert(ask(1, 100, ms[i]) == 84);
			pass((unsigned)ms[i] + 50);
			assert(seen.pulses == 1 && seen.on_ms == (unsigned)ms[i]);
			assert(seen.first > asked && seen.first <= asked + VIBRATION_STEP_MS);
			settle();
		}
	}
	reading_ms = 0;

	ask(1, 100, 3000);
	pass(3050);
	assert(seen.pulses == 3 && seen.on_ms == 1500 && seen.longest == 500);
	settle();
	ask(1, 100, -1);
	pass(6000);
	assert(seen.longest == 500 && seen.on_ms <= 3000);
	ask(1, 0, 0);
	settle();
}

struct want {
	int ms;
	unsigned pulses, on_ms;
};

static void midlet(void) {
#ifdef FW89_SGOLD_FULL
	static const struct want want[] = {{10, 0, 0}, {59, 0, 0}, {60, 1, 60}, {100, 1, 60},
	        {200, 1, 180}, {500, 2, 420}, {1000, 4, 780}};
	const unsigned longest = 240;
#else
	static const struct want want[] = {{10, 0, 0}, {59, 0, 0}, {60, 3, 30}, {100, 3, 30},
	        {200, 9, 90}, {500, 24, 240}, {1000, 48, 480}};
	const unsigned longest = 10;
#endif
	for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		assert(ask(1, 100 | JAVA, want[i].ms) == (want[i].ms < 60 ? 0 : 84));
		pass((unsigned)want[i].ms + 50);
		assert(seen.pulses == want[i].pulses && seen.on_ms == want[i].on_ms);
		assert(seen.longest <= longest);
		settle();
	}

	/* A second call has its own length, from its own time on. */
	ask(1, 100 | JAVA, 500);
	pass(200);
	uint64_t second = now;
	ask(1, 100 | JAVA, 100);
	pass(400);
	assert(seen.last <= second + 10 + 60 && seen.last > second + 30);
	settle();

	/* Too short a one leaves the vibration alone; 0 ends it. */
	ask(1, 100 | JAVA, 1000);
	pass(100);
	ask(1, 100 | JAVA, 20);
	pass(400);
	assert(seen.on_ms > 200);
	ask(1, 100 | JAVA, 0);
	assert(!output);
	settle();

	/* A game that asks with every frame doesn't turn the beat into a steady drive. */
	for (int i = 0; i < 33; i++) {
		ask(1, 100 | JAVA, 60);
		pass(30);
	}
#ifndef FW89_SGOLD_FULL
	assert(seen.longest == 10 && seen.on_ms <= 510);
#endif
	pass(100);
	settle();

	/* startVibrator() */
	ask(1, 100 | JAVA, -1);
	pass(6000);
	assert(seen.longest == longest && next != UINT64_MAX);
	ask(1, 0, 0);
	settle();

	locked = true;
	writes = 0;
	assert(ask(1, 100 | JAVA, 500) == 0);
	pass(600);
	assert(!writes && !seen.pulses);
	assert(ask(1, 100, 20) == 84); /* FW89's own are not locked */
	pass(50);
	assert(seen.on_ms == 20);
	locked = false;
	settle();
}

static void curves(void) {
	struct vibra_cal cal;
	uint8_t data[10 + 5 * 7] = {1, 5};
	for (unsigned i = 0; i < 5; i++) {
		uint8_t *p = &data[10 + 7 * i];
		p[0] = 2;
		p[1] = 0x0d;
		p[2] = 0x48;
		p[4] = 200;
		p[5] = 60 + 10 * i;
		p[6] = 40 + 10 * i;
	}
	for (unsigned i = 0; i < sizeof(data); i++)
		assert(!vibra_parse(&cal, data, i));
	assert(vibra_parse(&cal, data, sizeof(data)));
	assert(vibra_code(&cal, 19, 0, 0) == 0);
	assert(vibra_code(&cal, 20, 3400, 2630) == 50);
	assert(vibra_code(&cal, 29, 3500, 3280) == 42);
	assert(vibra_code(&cal, 30, 3500, 3000) == 50);
	assert(vibra_code(&cal, 89, 3600, 3000) == 58);
	assert(vibra_code(&cal, 90, 3200, 3000) == 84);
	assert(vibra_code(&cal, 100, 4300, 3000) == 67);
	assert(vibra_code(&cal, 101, 3500, 3000) < 0);
	assert(vibra_code(&cal, 100, 4301, 3000) < 0);
	assert(vibra_code(&cal, 100, 3500, 2629) < 0);
	assert(vibra_code(&cal, 100, 3500, 3281) < 0);
	data[44] = 101;
	assert(!vibra_parse(&cal, data, sizeof(data)) && !cal.n);
	data[44] = 80;
	data[16] = 61;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[16] = 40;
	data[14] = 0;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[13] = 255;
	assert(!vibra_parse(&cal, data, sizeof(data)));
	data[10] = 1;
	assert(!vibra_parse(&cal, data, sizeof(data)));
}

int main(void) {
	curves();
	assert(!vibration_start());
	assert(vibration_request(1, 100, 40, false, false) == -EBUSY);
	assert(vibration_request(1, 101, 40, true, false) == -EINVAL);
	assert(vibration_request(1, 101 | JAVA, 40, true, false) == -EINVAL);
	assert(vibration_request(1, 100, -2, true, false) == -EINVAL);
	lengths();
	midlet();

	/* The last request holds; only its sender may cancel it. */
	ask(1, 100, 40);
	pass(20);
	assert(ask(2, 60, 70) == 50);
	pass(15);
	ask(1, 0, 0);
	assert(output == 50);
	pass(100);
	assert(seen.pulses == 1 && seen.on_ms == 20 + 70);
	settle();

	/* Failed writes: a start ends at once, a stop is tried until it works. */
	write_failures = 2;
	ask(1, 100, 1000);
	pass(20);
	assert(!output);
	pass(100);
	settle();
	ask(1, 100, 50);
	pass(20);
	write_failures = 3;
	pass(300);
	settle();
	ask(1, 100, 500);
	pass(20);
	write_failures = 1;
	assert(vibration_request(1, 0, 0, true, false) == -EIO);
	next = vibration_step(now);
	settle();

	code_error = -ENODATA;
	assert(ask(1, 100, 50) == -ENODATA);
	code_error = 0;
	settle();

	ask(2, 100, 1000);
	pass(20);
	assert(output);
	vibration_shutdown();
	assert(!output && vibration_request(2, 100, 100, true, false) == -EBUSY);
	return 0;
}
