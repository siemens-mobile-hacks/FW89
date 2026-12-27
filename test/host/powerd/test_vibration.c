/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <platform/vibra.h>
#include <powerd/powerd.h>

#include "io.h"
#include "vibration.h"

#define JAVA    POWERD_VIBRATE_JAVA
#define PATTERN POWERD_VIBRATE_PATTERN

#ifdef FW89_SGOLD_FULL
enum { ON = 240, OFF = 130, JAVA_ON = 240, JAVA_OFF = 60, LONGEST = 1247 /* long_run */ };
#else
enum { ON = 500, OFF = 500, JAVA_ON = 10, JAVA_OFF = 10, LONGEST = 500 };
#endif

/* Made up: a pulse with the stock's shortest pause, one that changes its strength, a faint and
   a slow one. */
static const struct vibra_step pulse[] = {{60, 100}, {2, 0}};
static const struct vibra_step waves[] = {{10, 40}, {5, 100}, {20, 5}, {8, 60}, {30, 0}};
static const struct vibra_step slow[] = {{100, 50}, {150, 0}};
static const struct vibra_step long_run[] = {{250, 30}, {20, 100}, {2, 0}};
static const struct vibra_step no_pause[] = {{40, 50}, {40, 100}};
static struct vibra_pattern table[] = {{POWERD_PATTERN_STANDARD, 2, pulse},
        {POWERD_PATTERN_SHOCK, 2, no_pause},
        {POWERD_PATTERN_UFO, 5, waves}, {POWERD_PATTERN_PULSE, 2, slow},
        {POWERD_PATTERN_SWELL, 5, waves}, {POWERD_PATTERN_QUICK, 3, long_run}, {0, 0, NULL}};
const struct vibra_pattern *const vibration_patterns = table;

static uint64_t now = 1000, next = UINT64_MAX;
static int output, code_error, reading_ms;
static unsigned write_failures, write_ms /* the bus is busy */, writes;
static bool locked;

int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	assert(id == CLOCK_MONOTONIC);
	/* The phone's clock moves with the system tick. */
	uint64_t tick = now - now % VIBRATION_STEP_MS;
	ts->tv_sec = (time_t)(tick / 1000);
	ts->tv_nsec = (long)(tick % 1000) * 1000000;
	return 0;
}

bool power_vibra_init(void) {
	output = 0;
	return true;
}

unsigned power_vibra_least(void) {
	return 10;
}

int power_vibra_codes(const uint8_t *strength, uint8_t *code, unsigned n) {
	int most = 0;
	now += (uint64_t)reading_ms;
	for (unsigned i = 0; i < n; i++) {
		code[i] = strength[i] < 10 ? 0 : (uint8_t)(strength[i] * 84 / 100);
		most = code[i] > most ? code[i] : most;
	}
	return code_error ? code_error : most;
}

/* What the motor did since the last reset(). */
static struct {
	unsigned pulses, on_ms, longest, pulse, pause, shortest_pause, ms;
	uint64_t first, last;
} seen;

static void a_ms(void) {
	if (output) {
		if (!seen.pulse) {
			if (seen.pulses && seen.pause < seen.shortest_pause)
				seen.shortest_pause = seen.pause;
			seen.pulses++;
		}
		if (!seen.on_ms)
			seen.first = now;
		seen.on_ms++;
		seen.last = now + 1;
		seen.pause = 0;
		if (++seen.pulse > seen.longest)
			seen.longest = seen.pulse;
	} else {
		seen.pulse = 0;
		seen.pause++;
	}
	seen.ms++;
	now++;
}

bool power_vibra_write(unsigned code) {
	writes++;
	for (unsigned i = 0; i < write_ms; i++)
		a_ms();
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

static void reset(void) {
	seen = (__typeof__(seen)){.shortest_pause = 1000000, .pause = 1000000};
}

/* The thread's part, called only when it asked to be (or a request woke it), ms by ms. */
static void pass(unsigned ms) {
	while (ms--) {
		if (now % VIBRATION_STEP_MS == 0 && now >= next)
			next = vibration_step(now);
		a_ms();
	}
}

/* A request comes at any moment; the thread it wakes runs at once. */
static int ask(unsigned sender, int id, int ms) {
	int ret = vibration_request(sender, id, ms, true, locked);
	next = vibration_step(now - now % VIBRATION_STEP_MS);
	return ret;
}

/* Nothing vibrates, and the last run's pause is over. */
static void settle(void) {
	pass(1500);
	assert(!output && next == UINT64_MAX);
	reset();
}

static bool near(uint64_t a, uint64_t b, unsigned by) {
	return a + by >= b && b + by >= a;
}

/* A plain request: the stock's pulses, as long in all as asked, whenever it comes and however
   long the readings take. */
static void plain(void) {
	static const int ms[] = {10, 20, 50, 100, 200, 240, 500, 1000, 3000};
	for (unsigned i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) {
		for (unsigned phase = 0; phase < 10; phase += 3) {
			pass(phase);
			reading_ms = (int)phase * 5;
			uint64_t asked = now + (uint64_t)reading_ms;
			assert(ask(1, 100, ms[i]) == 84);
			pass((unsigned)ms[i] + 50);
			unsigned whole = (unsigned)ms[i] / (ON + OFF), rest = (unsigned)ms[i] % (ON + OFF);
			assert(near(seen.on_ms, whole * ON + (rest < ON ? rest : ON), 10 * (whole + 1)));
			assert(seen.longest <= ON + 10 && seen.shortest_pause >= OFF);
			assert(seen.first > asked && seen.first <= asked + VIBRATION_STEP_MS);
			settle();
		}
	}
	reading_ms = 0;
	ask(1, 100, -1);
	pass(70000); /* nobody cancels it */
	assert(near(seen.last, seen.first + 60000, ON + OFF));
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
#else
	static const struct want want[] = {{10, 0, 0}, {59, 0, 0}, {60, 3, 30}, {100, 3, 30},
	        {200, 9, 90}, {500, 24, 240}, {1000, 48, 480}};
#endif
	for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		assert(ask(1, 100 | JAVA, want[i].ms) == (want[i].ms < 60 ? 0 : 84));
		pass((unsigned)want[i].ms + 50);
		assert(seen.pulses == want[i].pulses && seen.on_ms == want[i].on_ms);
		assert(seen.longest <= JAVA_ON);
		settle();
	}

	/* A second call has its own length, from its own time on. */
	ask(1, 100 | JAVA, 500);
	pass(200);
	uint64_t second = now;
	ask(1, 100 | JAVA, 100);
	pass(400);
	assert(seen.last <= second + JAVA_OFF + 10 + 60 && seen.last > second + 30);
	settle();

	/* Too short a one leaves the vibration alone. */
	ask(1, 100 | JAVA, 1000);
	pass(100);
	ask(1, 100 | JAVA, 20);
	pass(400);
	assert(seen.on_ms > 200);
	/* vibrate(0): ignored, or the end; leaving the MIDlet ends it in any case. */
	ask(1, 100 | JAVA, 0);
	reset();
	pass(100);
#ifdef FW89_SGOLD_FULL
	assert(!seen.on_ms);
#else
	assert(seen.on_ms == 50);
#endif
	ask(1, JAVA, 0);
	assert(!output);
	settle();

	/* A game that asks with every frame doesn't turn the beat into a steady drive. */
	for (int i = 0; i < 100; i++) {
		ask(1, 100 | JAVA, 300);
		pass(30);
	}
	assert(seen.longest <= JAVA_ON && seen.shortest_pause >= 10);
	assert(seen.on_ms * (JAVA_ON + JAVA_OFF) <= (seen.ms + 100) * JAVA_ON);
	pass(400);
	settle();

	/* startVibrator() */
	ask(1, 100 | JAVA, -1);
	pass(6000);
	assert(seen.longest == JAVA_ON && next != UINT64_MAX);
	ask(1, 0, 0);
	settle();

	locked = true;
	writes = 0;
	assert(ask(1, 100 | JAVA, 500) == 0 && ask(1, 2 | PATTERN, 500) == 0);
	assert(ask(1, 100 | POWERD_VIBRATE_NOTE, 500) == 0);
	pass(600);
	assert(!writes && !seen.pulses);
	assert(ask(1, 100, 20) == 84); /* the motor's own test is not locked */
	pass(50);
	assert(seen.on_ms == 20);
	locked = false;
	settle();
}

static void patterns(void) {
	/* 60 ticks and 2 of pause: the beat keeps the stock's time, and the pause is never lost. */
	assert(ask(1, POWERD_PATTERN_STANDARD | PATTERN, 60000) == 84);
	pass(60100);
	unsigned rounds = 60000 * 13 / 60 / 62;
	assert(near(seen.pulses, rounds, 1) && seen.shortest_pause >= 10);
	assert(seen.longest <= 60 * 60 / 13 + 10 + 1);
	assert(near(seen.on_ms, rounds * 60 * 60 / 13, 60000 / 100));
	settle();

	/* Its own levels: one below the lowest is a pause. */
	ask(1, POWERD_PATTERN_UFO | PATTERN, POWERD_VIBRATE_ONCE);
	int levels[8], n = 0;
	uint64_t at[8];
	for (int last = 0; n < 8;) {
		pass(1);
		if (output != last) {
			at[n] = now;
			levels[n++] = last = output;
		}
		if (n == 5)
			break;
	}
	assert(levels[0] == 33 && levels[1] == 84 && levels[2] == 0 && levels[3] == 50 && !levels[4]);
	static const unsigned ticks[] = {10, 5, 20, 8};
	for (unsigned i = 0, sum = 0; i < 4; i++) {
		sum += ticks[i];
		assert(near(at[i + 1], at[0] + sum * 60 / 13, 10));
	}
	settle(); /* once: the pause at the end, and no more */

	/* Asked again in time it goes on, as if asked once. */
	for (int i = 0; i < 10; i++) {
		ask(1, POWERD_PATTERN_STANDARD | PATTERN, 900);
		pass(500);
	}
	assert(near(seen.pulses, 5000 * 13 / 60 / 62 + 1, 1));
	pass(1000);
	assert(near(seen.last, seen.first + 4500 + 900, 20));
	settle();

	/* Another one takes over, after a pause. */
	ask(1, POWERD_PATTERN_STANDARD | PATTERN, 900);
	pass(105);
	ask(1, POWERD_PATTERN_UFO | PATTERN, 900);
	pass(20);
	assert(output == 33 && seen.shortest_pause >= 10);
	ask(2, 0, 0);
	assert(output); /* not its sender */
	ask(1, PATTERN, 0);
	assert(!output);
	settle();

	/* A ringtone's notes and a game change nothing in it. */
	ask(1, POWERD_PATTERN_STANDARD | PATTERN, 900);
	pass(105);
	assert(ask(2, 100, 500) == -EBUSY && ask(2, 100 | JAVA, 500) == -EBUSY);
	assert(ask(1, 100, 500) == -EBUSY);
	pass(700);
	assert(seen.pulses == 3);
	settle();
	assert(ask(2, 100, 50) == 84);
	settle();

	/* The stock's test of the motor. */
	assert(ask(1, POWERD_PATTERN_TEST | PATTERN, 10000) == 84);
	pass(11000);
#ifndef FW89_SGOLD_FULL
	assert(near(seen.longest, 1000, 12) && near(seen.on_ms, 5000, 60));
#else
	assert(near(seen.longest, LONGEST, 12)); /* its own ring */
#endif
	settle();

	/* One this phone doesn't offer: its own. */
	assert(ask(1, POWERD_PATTERN_TRAIN | PATTERN, 1000) == 84);
	pass(1100);
#ifdef FW89_SGOLD_FULL
	assert(near(seen.longest, 900, 100));
#else
	assert(near(seen.longest, 60 * 60 / 13, 10));
#endif
	settle();

	/* An image without the stock's: plain pulses. */
	uint8_t first = table[0].number;
	table[0].number = 0;
	assert(ask(1, POWERD_PATTERN_TRAIN | PATTERN, 2000) == 84);
	for (int i = 0; i < 3; i++) {
		pass(500);
		ask(1, POWERD_PATTERN_TRAIN | PATTERN, 2000);
	}
	pass(2500);
	assert(seen.longest <= ON + 10 && seen.shortest_pause >= OFF && seen.pulses > 2);
	table[0].number = first;
	settle();

	int ring;
	uint32_t all = 0;
	for (const struct vibra_pattern *p = table; p->number; p++)
		all |= 1u << p->number;
#ifdef FW89_SGOLD_FULL
	/* slow: 462 ms of 1154; waves: 69 ms, 23 of 73 ticks; long_run: 1246 ms. */
	assert(vibration_offered("s65", &ring) & 1u << POWERD_PATTERN_PULSE);
	assert(ring == POWERD_PATTERN_PULSE);
	assert(!(vibration_offered("s65", &ring) & 1u << POWERD_PATTERN_QUICK));
	assert(vibration_offered("s66", &ring) == (1u << POWERD_PATTERN_SWELL | 1u << POWERD_PATTERN_UFO));
	assert(ring == POWERD_PATTERN_SWELL);
	/* One without a pause drives the motor more than any. */
	assert(vibration_offered("sl65", &ring) == (all & ~(1u << POWERD_PATTERN_SHOCK)) && ring == POWERD_PATTERN_QUICK);
#else
	assert(vibration_offered("el71", &ring) == all && ring == POWERD_PATTERN_STANDARD);
#endif
}

/* Several callers ask for everything at once, cancel and replace each other. Whatever they do,
   no run is longer than its kind's and the motor rests after each as the kind demands. */
static void attack(void) {
	/* Replaced again and again just before its pause, or cancelled there. */
	static const unsigned every[] = {20, 50, 110, 230, 250, 490, 510};
	for (unsigned i = 0; i < 2 * sizeof(every) / sizeof(every[0]); i++) {
		for (unsigned who = 0; who < 100; who++) {
			ask(1 + who % 3, 100, 5000);
			pass(every[i / 2]);
			if (i & 1)
				ask(1 + who % 3, 0, 0);
		}
		assert(seen.longest <= ON + 10);
		assert(every[i / 2] < 50 || seen.on_ms * 10 > seen.ms);
		assert((uint64_t)seen.on_ms * (ON + OFF) <= (uint64_t)(seen.ms + ON + OFF) * ON * 101 / 100);
		ask(1, 0, 0);
		ask(2, 0, 0);
		ask(3, 0, 0);
		settle();
	}

	/* The same with the patterns: their share of on time holds for any mix of starts and stops. */
	static const struct {
		uint8_t number;
		unsigned on, all; /* ticks */
	} shares[] = {{POWERD_PATTERN_STANDARD, 60, 62}, {POWERD_PATTERN_UFO, 23, 73},
	        {POWERD_PATTERN_PULSE, 100, 250}, {POWERD_PATTERN_QUICK, 270, 272}};
	for (unsigned i = 0; i < sizeof(shares) / sizeof(shares[0]); i++)
		for (unsigned after = 15; after < 1300; after += 85) {
			for (unsigned who = 0; who < 60; who++) {
				ask(1 + who % 2, shares[i].number | PATTERN, 5000);
				pass(after);
				if (who & 4)
					ask(1 + who % 2, 0, 0);
			}
			uint64_t most = ((uint64_t)seen.ms + 1300) * shares[i].on / shares[i].all;
			assert(seen.on_ms <= most + most / 50 + 10 * seen.pulses * (i == 1));
			ask(1, 0, 0);
			ask(2, 0, 0);
			settle();
		}

#ifndef FW89_SGOLD_FULL
	/* A pattern without a pause gets one. */
	ask(1, POWERD_PATTERN_SHOCK | PATTERN, 5000);
	pass(6000);
	assert(seen.pulses > 5 && seen.longest <= 2 * 80 * 60 / 13 + 20);
	settle();
#endif

	srand(1);
	for (int round = 0; round < 40; round++) {
		/* Only plain requests: the share of on time is theirs too. */
		bool only_plain = round % 2 == 0;
		for (int i = 0; i < 400; i++) {
			unsigned who = 1 + (unsigned)rand() % 4;
			int ms = rand() % 8 ? rand() % 1500 : -1;
			static const int numbers[] = {2, 4, 7, 8};
			switch (only_plain ? 0 : rand() % 4) {
			case 0: ask(who, rand() % 10 ? 100 : 0, ms); break;
			case 1: ask(who, 100 | JAVA, ms); break;
			case 2: ask(who, numbers[rand() % 4] | PATTERN, ms); break;
			default: ask(who, 0, 0); break;
			}
			pass((unsigned)rand() % (i % 50 ? 60 : 1200));
			assert(seen.longest <= LONGEST + 10);
			assert(seen.shortest_pause >= 10);
		}
		if (only_plain) {
			assert(seen.longest <= ON + 10);
			assert((uint64_t)seen.on_ms * (ON + OFF) <= (uint64_t)(seen.ms + ON + OFF) * ON * 102 / 100);
			assert(seen.on_ms * 10 > seen.ms); /* it did vibrate */
		}
		for (unsigned who = 1; who <= 4; who++)
			ask(who, 0, 0);
		settle();
	}
}

/* A request comes at any moment between two ticks: the pause is as long as the run before it wants. */
static void between_ticks(void) {
	static const struct {
		int id;
		unsigned on, off;
	} kinds[] = {{100, ON, OFF}, {100 | JAVA, JAVA_ON, JAVA_OFF}};
	for (unsigned k = 0; k < 2; k++)
		for (unsigned after = 11; after < 260; after++) {
			for (unsigned i = 0; i < 40; i++) {
				ask(1, kinds[k].id, 6000);
				pass(after);
				if (i % 2)
					ask(1, 0, 0);
			}
			if (getenv("SHOW"))
				printf("%x after %u: on %u of %u, a pause of %u\n", (unsigned)kinds[k].id, after,
				        seen.on_ms, seen.ms, seen.shortest_pause);
			assert(seen.shortest_pause >= VIBRATION_STEP_MS);
			assert((uint64_t)seen.on_ms * (kinds[k].on + kinds[k].off) <=
			        (uint64_t)(seen.ms + kinds[k].on + kinds[k].off) * kinds[k].on);
			ask(1, 0, 0);
			settle();
		}
}

/* A write that takes long: the motor turns until it has ended, and rests from then on. */
static void slow_bus(void) {
	static const unsigned late[] = {10, 20, 45};
	for (unsigned i = 0; i < sizeof(late) / sizeof(late[0]); i++) {
		reset();
		ask(1, 60, 5000);
		pass(100);
		write_ms = late[i];
		ask(1, 100, 5000);
		write_ms = 0;
		unsigned ran = seen.longest;
		pass(200);
		assert(ran >= 80 + late[i] && seen.pulses == 2);
		assert(seen.shortest_pause * ON >= ran * OFF);
		ask(1, 0, 0);
		settle();
	}
}

/* The motor's thread hangs with the motor on: the guard ends it, and again if a late write
   brings it back. */
static void guard(void) {
	assert(vibration_guard(now) == UINT64_MAX);
	ask(1, 100, 5000);
	pass(20);
	assert(output);
	uint64_t since = now, wake = now;
	while (output) {
		now = wake;
		wake = vibration_guard(now);
		assert(wake > now && now < since + 1000);
	}
	assert(now >= since + ON && now <= since + ON + 300);
	output = 84;
	now = wake;
	vibration_guard(now);
	assert(!output);
	/* The thread is back: the run was too long, so it goes on with a pause. */
	next = vibration_step(now - now % VIBRATION_STEP_MS);
	assert(!output);
	pass(10000);
	assert(vibration_guard(now) == UINT64_MAX);
	settle();

	/* While all is well, it has nothing to do. */
	ask(1, POWERD_PATTERN_QUICK | PATTERN, 20000);
	for (int i = 0; i < 25000; i++) {
		pass(1);
		int was = output;
		vibration_guard(now);
		assert(output == was);
	}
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
	reset();
#ifdef FW89_SGOLD_FULL
	assert(!vibration_start("sl65"));
#else
	assert(!vibration_start("el71"));
#endif
	assert(vibration_request(1, 100, 40, false, false) == -EBUSY);
	assert(vibration_request(1, 101, 40, true, false) == -EINVAL);
	assert(vibration_request(1, 101 | JAVA, 40, true, false) == -EINVAL);
	assert(vibration_request(1, 100, -2, true, false) == -EINVAL);
	assert(vibration_request(1, 2 | PATTERN, -3, true, false) == -EINVAL);
	assert(vibration_request(1, 0x1000, 40, true, false) == -EINVAL);
	plain();
	midlet();
	patterns();
	attack();
	between_ticks();
	slow_bus();
	guard();

	/* The last request holds; only its sender may cancel it. */
	ask(1, 100, 40);
	pass(20);
	assert(ask(2, 60, 70) == 50);
	pass(65);
	ask(1, 0, 0);
	assert(output == 50);
	settle();

	/* Failed writes: a start ends at once, a stop is tried until it works. */
	write_failures = 2;
	ask(1, 100, 1000);
	pass(20);
	assert(!output);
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
	assert(vibration_guard(now) == UINT64_MAX);
	return 0;
}
