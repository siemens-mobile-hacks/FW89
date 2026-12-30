// SPDX-License-Identifier: MIT
/*
 * hal/src/cfi with platform/flashmap against the model of the EL71's flash (intel_chip.h): an
 * operation that outlasts its time limit leaves the flash alone until it has ended, and reads go
 * beside an erase: two readers and a writer that the scheduler below switches between at any
 * reading of the clock and inside every copy.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/flashmap.h>

#include "intel_chip.h"

static int failures;

#define CHECK(cond, ...)                                    \
	do {                                                    \
		if (!(cond)) {                                      \
			failures++;                                     \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
			printf(__VA_ARGS__);                            \
			printf("\n");                                   \
		}                                                   \
	} while (0)

/* One thread runs at a time; the chip's clock is the only one. */
#define THREADS 3
static struct {
	bool on, held;
	unsigned now;
	uint32_t random;
	bool ended[THREADS];
	uint64_t wake[THREADS];
	pthread_mutex_t m;
	pthread_cond_t c;
} sched = {.m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER};
static _Thread_local unsigned self;

static uint32_t rnd(uint32_t below) {
	sched.random = sched.random * 1103515245u + 12345u;
	return (sched.random >> 8) % below;
}

/* sched.m held. */
static void pass_on(void) {
	unsigned ready[THREADS], n = 0;
	uint64_t first = UINT64_MAX;

	for (unsigned i = 0; i < THREADS; i++)
		if (!sched.ended[i] && sched.wake[i] < first)
			first = sched.wake[i];
	if (first == UINT64_MAX)
		return;
	if (first > intel_now)
		intel_now = first;
	for (unsigned i = 0; i < THREADS; i++)
		if (!sched.ended[i] && sched.wake[i] <= intel_now)
			ready[n++] = i;
	sched.now = ready[rnd(n)];
	pthread_cond_broadcast(&sched.c);
}

static void turn(void) {
	pthread_mutex_lock(&sched.m);
	pass_on();
	while (sched.now != self)
		pthread_cond_wait(&sched.c, &sched.m);
	pthread_mutex_unlock(&sched.m);
}

static void preempt(unsigned one_in) {
	if (sched.on && !sched.held && !rnd(one_in))
		turn();
}

static void (*on_yield)(void), (*on_sleep)(void);

void hal_sched_yield(void) {
	if (on_yield)
		on_yield();
	CHECK(!sched.held, "yield with the scheduler held");
	if (sched.on)
		turn();
}

void hal_sched_hold(bool on) {
	if (on)
		preempt(4);
	CHECK(sched.held != on, "the scheduler held twice");
	sched.held = on;
	if (!on)
		preempt(4);
}

uint32_t hal_stm_us(void) {
	preempt(8);
	return (uint32_t)(intel_now += 7);
}

uint64_t hal_time_us(void) {
	return intel_now;
}

void hal_msleep(uint32_t ms) {
	CHECK(!sched.held, "asleep with the scheduler held");
	if (!sched.on) {
		intel_now += ms * 1000;
		if (on_sleep)
			on_sleep();
		return;
	}
	sched.wake[self] = intel_now + ms * 1000;
	turn();
}

bool hal_pmic_wdt_poll_sram(void) {
	return false;
}

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)m;
	(void)timeout_ms;
	return true;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}

void hal_panic(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	exit(1);
}

static void start(void) {
	intel_init();
	int err = flashmap_init();
	CHECK(err == 0, "flashmap_init: %s", hal_cfi_strerror(err));
}

static void good(const char *what) {
	CHECK(!intel_bad, "%s: %s", what, intel_bad_what);
}

static void test_basic(void) {
	uint8_t buf[600], back[600];

	start();
	const struct hal_cfi_chip *c = flashmap_chip(flashmap_data()->start);
	CHECK(c && c->cmdset == HAL_CFI_CMDSET_INTEL_PERF && c->part[0].size == CHIP_PART &&
	                c->part[0].count == 8 && c->region[0].size == CHIP_BLOCK,
	        "geometry");
	/* A replacement S29WS256N can suspend on EL71. D38 still forbids changing its DYBs. */
	const struct hal_cfi_chip replacement = {.cmdset = HAL_CFI_CMDSET_AMD, .vendor = 1,
	        .device = 0x227E, .device2 = 0x2230, .features = HAL_CFI_FEAT_PROGRAM_SUSPEND};
	CHECK(!hal_cfi_has_dyb(&replacement) && !hal_cfi_exit_known(&replacement),
	        "EL71 replacement remains outside the DYB and crash writers");
	for (unsigned i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i * 7 + 1);
	CHECK(flashmap_program(0x1000, buf, sizeof(buf)) == 0, "program");
	CHECK(flashmap_read(0x1000, back, sizeof(back)) == 0 && !memcmp(buf, back, sizeof(buf)), "read back");
	CHECK(flashmap_erase(0) == 0 && flashmap_block_erased(0), "erase");
	CHECK(!hal_cfi_busy() && hal_cfi_settle() == 0, "idle");
	good("basic");
}

/* Nothing goes to the chip but status reads while the operation may still run. */
static void refused_until_released(uint32_t off, const char *what) {
	uint8_t buf[16] = {1, 2, 3, 4};
	const struct hal_cfi_chip *c = flashmap_chip(flashmap_data()->start);
	uint32_t at = flashmap_data()->start + off;
	unsigned programs = intel_programs, erases = intel_erases;

	CHECK(hal_cfi_busy(), "%s: marked busy", what);
	CHECK(flashmap_program(CHIP_BLOCK * 3, buf, 16) == HAL_CFI_ERR_BUSY, "%s: program refused", what);
	CHECK(flashmap_program(CHIP_PART * 2, buf, 16) == HAL_CFI_ERR_BUSY,
	        "%s: program in another partition refused", what);
	CHECK(flashmap_erase(CHIP_BLOCK * 3) == HAL_CFI_ERR_BUSY, "%s: erase refused", what);
	CHECK(flashmap_blank_check(CHIP_BLOCK * 3) == HAL_CFI_ERR_BUSY, "%s: blank check refused", what);
	CHECK(hal_cfi_lock_state(c, at) == HAL_CFI_ERR_BUSY, "%s: lock state refused", what);
	CHECK(!flashmap_apps_hold(true), "%s: the installer refused", what);
	CHECK(hal_cfi_settle() == HAL_CFI_ERR_BUSY && hal_cfi_busy(), "%s: still busy", what);
	CHECK(intel_programs == programs && intel_erases == erases, "%s: nothing started", what);
	good(what);
}

static void test_timeouts(void) {
	uint8_t buf[64], back[64];

	memset(buf, 0x5A, sizeof(buf));
	start();
	intel_stuck_next = true;
	uint64_t t0 = intel_now;
	CHECK(flashmap_erase(CHIP_BLOCK) == HAL_CFI_ERR_TIMEOUT, "an erase that doesn't end");
	CHECK(intel_now - t0 >= 10000000 && intel_now - t0 < 11000000, "after %llu us",
	        (unsigned long long)(intel_now - t0));
	refused_until_released(CHIP_BLOCK, "erase");
	intel_release();
	CHECK(hal_cfi_settle() == 0 && !hal_cfi_busy(), "settled once it ended");
	CHECK(flashmap_read(CHIP_BLOCK, back, sizeof(back)) == 0, "reads array data again");
	CHECK(flashmap_program(CHIP_BLOCK, buf, sizeof(buf)) == 0, "works again");
	good("after the erase");

	start();
	intel_stuck_next = true;
	t0 = intel_now;
	CHECK(flashmap_program(0x400, buf, sizeof(buf)) == HAL_CFI_ERR_TIMEOUT, "a program that doesn't end");
	CHECK(intel_now - t0 >= 10000 && intel_now - t0 < 20000, "after %llu us",
	        (unsigned long long)(intel_now - t0));
	refused_until_released(0x400, "program");
	intel_release();
	/* The next operation finds the chip ready by itself. */
	CHECK(flashmap_program(0x800, buf, sizeof(buf)) == 0, "the next program works");
	CHECK(flashmap_read(0x400, back, sizeof(back)) == 0 && !memcmp(buf, back, sizeof(buf)),
	        "the late program's data is there");
	good("after the program");

	/* The chip gives no write buffer: it may still take the next word as a count. */
	start();
	intel_no_buffer = true;
	CHECK(flashmap_program(0x400, buf, sizeof(buf)) == HAL_CFI_ERR_TIMEOUT, "no write buffer");
	unsigned commands = intel_commands;
	intel_no_buffer = false;
	refused_until_released(0x400, "write buffer");
	CHECK(intel_commands == commands, "no command until a restart");
}

static bool greedy; /* reader 1 never pauses and nothing holds it up */

/* What a copy gets: other threads run in the middle of it, with whatever they do to the chip. */
static const void *racy(uint32_t addr) {
	static _Thread_local uint8_t copy[2048];

	for (unsigned i = 0; i < sizeof(copy) && addr + i < CHIP_BASE + CHIP_SIZE; i += 2) {
		uint16_t v = intel_peek(addr + i);
		memcpy(copy + i, &v, 2);
		if (i % 64 == 0) {
			intel_now += 5;
			preempt(16);
			/* A more urgent thread runs for some ms. */
			if (!sched.held && !greedy && rnd(200) == 0)
				hal_msleep(1 + rnd(12));
		}
	}
	return copy;
}

/* The data driver's lock and its count (os/nuttx/boards/pmb887x/src/fw89_data.c). */
static volatile uint32_t seq;

static void take(void) {
	while (seq & 1)
		hal_msleep(1);
	seq++;
}

static void give(void) {
	seq++;
}

static int beside_reads;

static int copy(uint32_t off, void *buf, uint32_t len) {
	for (;;) {
		uint32_t was = seq;

		if (!(was & 1) && !hal_cfi_busy()) {
			flashmap_read(off, buf, len);
			if (seq == was)
				return 0;
		}
		if (flashmap_read_beside(off, buf, len)) {
			beside_reads++;
			return 0;
		}
		for (int ms = 0; (seq & 1) && ms < 10; ms++)
			hal_msleep(1);
		if (!(seq & 1))
			break;
	}
	seq++;
	int err = hal_cfi_settle();
	if (!err)
		err = flashmap_read(off, buf, len);
	give();
	return err;
}

#define ERASED_BLOCK 5u /* partition 0 of the data region's, the writer's */
#define PER_PART     (CHIP_PART / CHIP_BLOCK)

static uint8_t pattern(uint32_t off) {
	return (uint8_t)(off * 31 + (off >> 11));
}

static uint32_t first_in_part; /* the data region's first block at a partition's start */
static bool writer_done;
static uint64_t longest[THREADS];
static uint32_t longest_erase;
static unsigned suspends;

/* Reader 1 stays in the partition being erased, reader 2 in the next one. */
static void read_all(void) {
	uint8_t buf[1500];
	uint32_t base = (first_in_part + (self == 1 ? 0 : PER_PART)) * CHIP_BLOCK;

	while (!writer_done) {
		uint32_t block = 8 + rnd(8), len = 2 + rnd(sizeof(buf) - 2);
		uint32_t off = base + block * CHIP_BLOCK + rnd(8192);
		uint64_t t0 = intel_now;
		int err = copy(off, buf, len);
		uint64_t took = intel_now - t0;
		CHECK(!err, "read: %s", hal_cfi_strerror(err));
		for (uint32_t i = 0; i < len; i++)
			if (buf[i] != pattern(off + i)) {
				CHECK(false, "reader %u got %02x at %x, not %02x", self, buf[i], off + i,
				        pattern(off + i));
				break;
			}
		if (took > longest[self])
			longest[self] = took;
		CHECK(!flashmap_read_beside((first_in_part + ERASED_BLOCK) * CHIP_BLOCK + 64, buf, 16),
		        "a read of the block being erased");
		if (!greedy && rnd(3) == 0)
			hal_msleep(1 + rnd(20));
	}
}

static void write_all(void) {
	uint8_t data[512];
	uint32_t off = (first_in_part + ERASED_BLOCK) * CHIP_BLOCK;

	memset(data, 0x77, sizeof(data));
	for (int i = 0; i < 6; i++) {
		struct flashmap_erase_stats stats;
		take();
		int err = flashmap_program(off + 512, data, sizeof(data));
		give();
		take();
		err = err ? err : flashmap_erase(off);
		flashmap_get_erase_stats(&stats);
		give();
		CHECK(!err, "writer: %s", hal_cfi_strerror(err));
		CHECK(intel_mem(flashmap_data()->start + off + 512)[0] == 0xFF, "erased");
		suspends += stats.suspends;
		if (stats.ms > longest_erase)
			longest_erase = stats.ms;
		hal_msleep(30);
	}
	writer_done = true;
}

static void *run_thread(void *arg) {
	self = (unsigned)(uintptr_t)arg;
	pthread_mutex_lock(&sched.m);
	while (sched.now != self)
		pthread_cond_wait(&sched.c, &sched.m);
	pthread_mutex_unlock(&sched.m);
	if (self)
		read_all();
	else
		write_all();
	pthread_mutex_lock(&sched.m);
	sched.ended[self] = true;
	pass_on();
	pthread_mutex_unlock(&sched.m);
	return NULL;
}

static void race(uint32_t seed, bool suspend) {
	pthread_t t[THREADS];

	start();
	const struct flashmap_data *d = flashmap_data();
	first_in_part = (CHIP_PART - (d->start - CHIP_BASE) % CHIP_PART) % CHIP_PART / CHIP_BLOCK;
	for (unsigned part = 0; part < 2; part++)
		for (uint32_t block = 8; block < 16; block++)
			for (uint32_t i = 0; i < 10240; i++) {
				uint32_t off = (first_in_part + part * PER_PART + block) * CHIP_BLOCK + i;
				*intel_mem(d->start + off) = pattern(off);
			}
	flashmap_set_erase_suspend(suspend);
	flashmap_reset_stats();
	greedy = seed % 4 == 1;
	memset(longest, 0, sizeof(longest));
	writer_done = false;
	seq = suspends = longest_erase = 0;
	beside_reads = 0;
	memset(sched.ended, 0, sizeof(sched.ended));
	memset(sched.wake, 0, sizeof(sched.wake));
	sched.random = seed;
	sched.now = 0;
	intel_racy = racy;
	sched.on = true;
	for (unsigned i = 0; i < THREADS; i++)
		pthread_create(&t[i], NULL, run_thread, (void *)(uintptr_t)i);
	for (unsigned i = 0; i < THREADS; i++)
		pthread_join(t[i], NULL);
	sched.on = false;
	intel_racy = NULL;
	CHECK(!hal_cfi_busy() && !intel_busy(), "seed %u: the chip is idle", seed);
	CHECK(beside_reads, "seed %u: no read went beside an erase", seed);
	CHECK(longest[2] < 200000, "seed %u: %llu us for a read of another partition", seed,
	        (unsigned long long)longest[2]);
	struct flashmap_program_stats programs;
	flashmap_get_program_stats(&programs);
	CHECK(intel_suspends >= intel_resumes && intel_resumes == suspends + programs.suspends,
	        "seed %u: %u erase and %u program suspends, %u resumes", seed, suspends,
	        programs.suspends, intel_resumes);
	if (suspend) {
		CHECK(suspends, "seed %u: no erase suspended", seed);
		CHECK(longest[1] < 200000, "seed %u: %llu us for a read of the erase's partition", seed,
		        (unsigned long long)longest[1]);
		CHECK(longest_erase < 3500, "seed %u: an erase took %u ms", seed, longest_erase);
	} else {
		CHECK(!suspends && longest[1] > 500000, "seed %u: without erase suspend a read waits",
		        seed);
	}
	good("reads beside an erase");
	flashmap_set_erase_suspend(false);
}

/* An erase left running: what flashmap_erase() does, up to its first sleep. */
static const struct hal_cfi_chip *begin_erase(uint32_t at) {
	const struct hal_cfi_chip *c = flashmap_chip(at);

	CHECK(!hal_cfi_unlock(c, at) && !hal_cfi_erase_start(c, at), "erase start");
	intel_now += 5000;
	return c;
}

static uint32_t program_off;

static void read_during_program(void) {
	uint8_t data[512];
	uint32_t other = program_off + CHIP_PART;
	CHECK(hal_cfi_busy() && intel_busy(), "writer yielded before completion");
	CHECK(!flashmap_read_beside(program_off + 4096, data, 16), "target block");
	CHECK(!flashmap_read_beside(program_off - 2, data, 4), "range entering target");
	CHECK(flashmap_read_beside(other, data, sizeof(data)) && data[0] == 0x33, "other partition");
	CHECK(intel_suspends == intel_resumes, "other partition never suspends");
	CHECK(flashmap_read_beside(program_off + CHIP_BLOCK, data, sizeof(data)) && data[0] == 0x55,
	        "same partition data");
	CHECK(intel_busy() && !intel_suspended(), "resumed before returning to reader");
	CHECK(!flashmap_read_beside(program_off + CHIP_BLOCK, data, sizeof(data)),
	        "one pause per command");
}

static void read_after_timeout(void) {
	uint8_t data[16];
	CHECK(!flashmap_read_beside(program_off + CHIP_BLOCK, data, sizeof(data)),
	        "unconfirmed suspend must wait");
	CHECK(flashmap_read_beside(program_off + CHIP_PART, data, sizeof(data)) && data[0] == 0x33,
	        "other partitions remain readable");
}

static void test_programs(void) {
	uint8_t data[2048];
	struct flashmap_program_stats stats;
	start();
	uint32_t first = flashmap_data()->start;
	program_off = CHIP_PART - first % CHIP_PART + CHIP_BLOCK;
	uint32_t at = first + program_off;
	*intel_mem(at + CHIP_PART) = 0x33;
	*intel_mem(at + CHIP_BLOCK) = 0x55;
	memset(data, 0x55, sizeof(data));
	flashmap_reset_stats();
	on_yield = read_during_program;
	CHECK(!flashmap_program(program_off + 16, data, sizeof(data)), "three buffers");
	CHECK(!flashmap_program(program_off + 16, data, sizeof(data)), "identical buffers");
	data[0] = 0x11;
	CHECK(!flashmap_program(program_off + 16, data, sizeof(data)), "one changed word");
	on_yield = NULL;
	flashmap_get_program_stats(&stats);
	CHECK(stats.commands == 4 && stats.suspends == 4 && stats.yields == 4 && stats.parallel == 4,
	        "programs %u suspends %u yields %u parallel %u", stats.commands, stats.suspends,
	        stats.yields, stats.parallel);
	CHECK(!stats.suspend_failed && intel_suspends == 4 && intel_resumes == 4 &&
	                !memcmp(intel_mem(at + 16), data, sizeof(data)), "all operations verified");
	good("a read during each program");

	intel_program_us = 1000;
	intel_suspend_us = 400;
	on_yield = read_after_timeout;
	CHECK(!flashmap_program(program_off + 4096, data, sizeof(data)), "two buffers");
	on_yield = NULL;
	flashmap_get_program_stats(&stats);
	CHECK(stats.suspend_failed && intel_suspends == 5 && intel_resumes == 5,
	        "writer resumed once, no second attempt");
	CHECK(!memcmp(intel_mem(at + 4096), data, sizeof(data)), "verified after late suspend");
	good("program suspension disabled after a timeout");
}

static int complete_program(void) {
	int r;
	while ((r = hal_cfi_program_poll()) == 1)
		;
	return r ? r : hal_cfi_program_next();
}

static struct {
	bool on, masked;
	unsigned priority, remaining, interval_us, service_us, lost;
	uint64_t next;
} load_irq;

uint32_t __real_cfi_irq_mask(void);
void __real_cfi_irq_restore(uint32_t state);
uint32_t __real_cfi_time_us(void);

uint32_t __wrap_cfi_irq_mask(void) {
	uint32_t state = __real_cfi_irq_mask();
	if (load_irq.on && !load_irq.next)
		load_irq.next = intel_now + 20;
	return load_irq.masked ? 0x80u : state;
}

void __wrap_cfi_irq_restore(uint32_t state) {
	__real_cfi_irq_restore(state);
	if (!load_irq.on || state || !load_irq.remaining || intel_now < load_irq.next)
		return;
	/* RXB holds one byte even if several events arrived before the unmask. */
	unsigned arrived = 1 + (intel_now - load_irq.next) / load_irq.interval_us;
	if (arrived > load_irq.remaining)
		arrived = load_irq.remaining;
	load_irq.remaining -= arrived;
	load_irq.next += arrived * load_irq.interval_us;
	load_irq.lost += arrived - 1;
	intel_now += load_irq.service_us;
}

bool __wrap_cfi_irq_waiting(uint32_t state, unsigned min_priority) {
	return load_irq.on && !state && load_irq.remaining && intel_now >= load_irq.next &&
	       load_irq.priority >= min_priority;
}

uint32_t __wrap_cfi_time_us(void) {
	return load_irq.on ? (uint32_t)intel_now : __real_cfi_time_us();
}

static int test_load_restarts(void) {
	const struct {
		const char *name;
		unsigned priority, count, interval_us, service_us, restarts;
		bool check_rx, masked, apps;
	} cases[] = {
		{"ordinary IRQ storm", HAL_IRQ_PRIO_DEFAULT, 10000, 1, 0, 8, false, false, false},
		/* Procedure byte, 23 data bytes and two status bytes, as on the S68. */
		{"fast card", HAL_IRQ_PRIO_LOW_LATENCY, 26, 118, 0, 26, true, false, false},
		{"urgent IRQ count limit", HAL_IRQ_PRIO_LOW_LATENCY + 1, 10000, 1, 0, 32, false, false, false},
		{"urgent IRQ time limit", HAL_IRQ_PRIO_LOW_LATENCY, 10000, 1, 1000, 11, false, false, false},
		{"IRQs already masked", HAL_IRQ_PRIO_LOW_LATENCY, 10000, 1, 0, 0, false, true, false},
		{"unwritable abort partner", HAL_IRQ_PRIO_LOW_LATENCY, 10000, 1, 0, 0, false, false, true},
	};
	const uint32_t pair_size = 2 * CHIP_BLOCK;
	uint8_t data[1024];
	memset(data, 0x55, sizeof(data));
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		start();
		uint32_t disk = flashmap_data()->start;
		uint32_t at = cases[i].apps ? (disk & ~(pair_size - 1u)) - pair_size
		                           : (disk + pair_size - 1u) & ~(pair_size - 1u);
		const struct hal_cfi_chip *chip = flashmap_chip(at);
		if (cases[i].apps)
			CHECK(!hal_cfi_apps_open(at, CHIP_BLOCK), "open the apps block");
		CHECK(!hal_cfi_unlock(chip, at), "%s: unlock", cases[i].name);

		uint32_t longest, before, after;
		hal_cfi_load_stats(&longest, &before);
		load_irq.on = true;
		load_irq.masked = cases[i].masked;
		load_irq.priority = cases[i].priority;
		load_irq.remaining = cases[i].count;
		load_irq.interval_us = cases[i].interval_us;
		load_irq.service_us = cases[i].service_us;
		load_irq.lost = 0;
		load_irq.next = 0;
		int ret = hal_cfi_program_start(chip, at, data, sizeof(data));
		load_irq.on = load_irq.masked = false;
		hal_cfi_load_stats(&longest, &after);
		CHECK(after - before == cases[i].restarts, "%s: %u restarts, expected %u", cases[i].name,
		        after - before, cases[i].restarts);
		if (cases[i].check_rx)
			CHECK(!load_irq.remaining && !load_irq.lost, "%s: %u pending, %u lost", cases[i].name,
			        load_irq.remaining, load_irq.lost);
		CHECK(ret == 1 && !complete_program() && intel_buffer_words == 512 && intel_programs == 1 &&
		                !memcmp(intel_mem(at), data, sizeof(data)), "%s: verify the full program",
		        cases[i].name);
		if (cases[i].apps)
			CHECK(!hal_cfi_apps_open(0, 0), "close the apps block");
		good(cases[i].name);
	}
	return failures != 0;
}

static void test_program_faults(void) {
	uint8_t data[64] = {0x44};
	start();
	uint32_t at = (flashmap_data()->start + CHIP_PART) & ~(CHIP_PART - 1u);
	struct hal_cfi_chip c = *flashmap_chip(at);
	uint32_t near = at + CHIP_BLOCK;
	CHECK(!hal_cfi_unlock(&c, at), "unlocked");
	CHECK(hal_cfi_program_start(&c, at + 1, data, sizeof(data)) == HAL_CFI_ERR_PARAM,
	        "odd address");
	CHECK(hal_cfi_program_start(&c, near - 2, data, sizeof(data)) == HAL_CFI_ERR_PARAM,
	        "two blocks");
	CHECK(hal_cfi_program_start(&c, c.base, data, 2) == HAL_CFI_ERR_REFUSED, "kept bytes");
	c.features &= ~HAL_CFI_FEAT_PROGRAM_SUSPEND;
	CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "started");
	CHECK(hal_cfi_program_access(near, 2, true) == HAL_CFI_WAIT &&
	                hal_cfi_program_access(at + CHIP_PART, 2, true) == HAL_CFI_READ,
	        "no suspend bit");
	CHECK(!intel_suspends && !complete_program(), "ordinary polling");
	c.features |= HAL_CFI_FEAT_PROGRAM_SUSPEND;

	/* A completion racing the command is never resumed. */
	intel_program_us = 30;
	intel_suspend_us = 60;
	CHECK(hal_cfi_program_start(&c, at + 64, data, sizeof(data)) == 1, "short program");
	CHECK(hal_cfi_program_access(near, 2, true) != HAL_CFI_SUSPENDED &&
	                !complete_program() && !intel_resumes, "finished during suspend");

	intel_program_us = 1000;
	intel_suspend_us = 400;
	intel_now = UINT32_MAX - 120u;
	CHECK(hal_cfi_program_start(&c, at + 128, data, sizeof(data)) == 1, "late suspend");
	CHECK(hal_cfi_program_access(near, 2, true) == HAL_CFI_SUSPEND_TIMEOUT, "no data yet");
	CHECK(!complete_program() && intel_resumes == 1, "writer resumed a late suspend");

	/* The writer and the suspend both time out. Only settle may restart it. */
	intel_program_us = 50000;
	intel_suspend_us = 15000;
	CHECK(hal_cfi_program_start(&c, at + 192, data, sizeof(data)) == 1, "long program");
	CHECK(hal_cfi_program_access(near, 2, true) == HAL_CFI_SUSPEND_TIMEOUT, "late again");
	CHECK(complete_program() == HAL_CFI_ERR_TIMEOUT && hal_cfi_busy(), "quarantine");
	intel_now += 6000;
	CHECK(hal_cfi_settle() == HAL_CFI_ERR_BUSY && intel_resumes == 2 && hal_cfi_busy(),
	        "settle resumed the program");
	intel_now += 60000;
	CHECK(!hal_cfi_settle() && !hal_cfi_busy() && !memcmp(intel_mem(at + 192), data, sizeof(data)),
	        "settled only after completion");

	intel_program_us = 1000;
	intel_suspend_us = 64;
	intel_irq_after_busy_us = 250;
	CHECK(hal_cfi_program_start(&c, at + 256, data, sizeof(data)) == 1, "interrupted");
	CHECK(hal_cfi_program_access(near, 2, true) == HAL_CFI_SUSPENDED && !intel_irq_after_busy_us,
	        "suspend acknowledged during IRQ");
	hal_cfi_program_resume();
	CHECK(!complete_program() && intel_resumes == 3, "resumed after IRQ");
	good("program suspend races");
}

static int crash_in_program(unsigned mode) {
	bool late = mode & 1, nested = mode & 2;
	uint8_t data[64] = {0x33};
	struct hal_cfi_crash out;
	start();
	uint32_t at = (flashmap_data()->start + CHIP_PART) & ~(CHIP_PART - 1u);
	uint32_t exit = fw89_board()->exit_start;
	const struct hal_cfi_chip *c = flashmap_chip(at);
	if (nested) {
		*intel_mem(at + 2 * CHIP_BLOCK) = 0;
		begin_erase(at + 2 * CHIP_BLOCK);
		CHECK(hal_cfi_suspend(c, at + 2 * CHIP_BLOCK) == 1, "outer erase suspended");
	}
	CHECK(!hal_cfi_unlock(c, at), "unlock");
	intel_suspend_us = late ? 350 : 20;
	CHECK(hal_cfi_program_start(c, at, data, sizeof(data)) == 1, "launch");
	CHECK(hal_cfi_program_access(at + CHIP_BLOCK, 2, true) ==
	                (late ? HAL_CFI_SUSPEND_TIMEOUT : HAL_CFI_SUSPENDED), "suspend");
	CHECK(!hal_cfi_crash_program(c, exit, data, 6, true, 1000000, true, &out),
	        "EXIT after a suspended program");
	CHECK(!memcmp(intel_mem(at), data, sizeof(data)) && !memcmp(intel_mem(exit), data, 6) &&
	                intel_resumes == 1u + nested && !intel_busy(),
	        "both programs finished");
	if (nested)
		CHECK(*intel_mem(at + 2 * CHIP_BLOCK) == 0xff, "panic finished outer erase");
	good("panic in program suspend");
	return failures != 0;
}

static uint32_t outer_off;
static const uint16_t nested_data[] = {0xa501, 0x350a, 0x4b00, 0x5b55};

static void nested_reader(void) {
	uint8_t buf[8];
	on_yield = NULL;
	CHECK(!flashmap_read_beside(outer_off, buf, sizeof(buf)), "exclude outer erase");
	CHECK(!flashmap_read_beside(outer_off + CHIP_BLOCK, buf, sizeof(buf)), "exclude inner program");
	CHECK(flashmap_read_beside(outer_off + 2 * CHIP_BLOCK, buf, sizeof(buf)) && buf[0] == 0x31,
	        "read a third block");
}

static void nested_writer(void) {
	int err = 1;
	uint32_t off = outer_off + CHIP_BLOCK;
	on_sleep = NULL;
	intel_now += 5000;
	CHECK(!flashmap_program_beside(outer_off, nested_data, 2, &err), "same block");
	CHECK(!flashmap_program_beside(off + CHIP_PART, nested_data, 2, &err), "other partition");
	CHECK(!flashmap_program_beside(off + 1022, nested_data, 4, &err), "two buffers");
	flashmap_set_erase_suspend(false);
	CHECK(!flashmap_program_beside(off, nested_data, 2, &err), "setting off");
	flashmap_set_erase_suspend(true);
	CHECK(!intel_suspends, "no ineligible suspend");
	on_yield = nested_reader;
	CHECK(flashmap_program_beside(off, nested_data, sizeof(nested_data), &err) && !err,
	        "nested write %d", err);
	CHECK(!on_yield && intel_busy() && !intel_suspended(), "outer erase running again");
	on_yield = NULL;
}

static void test_nested(void) {
	start();
	uint32_t first = flashmap_data()->start;
	outer_off = CHIP_PART - first % CHIP_PART;
	uint32_t at = first + outer_off;
	*intel_mem(at) = 0;
	*intel_mem(at + 2 * CHIP_BLOCK) = 0x31;
	flashmap_reset_stats();
	flashmap_set_erase_suspend(true);
	on_sleep = nested_writer;
	CHECK(!flashmap_erase(outer_off) && !on_sleep, "outer erase");
	flashmap_set_erase_suspend(false);
	struct flashmap_program_stats stats;
	flashmap_get_program_stats(&stats);
	CHECK(stats.nested == 1 && stats.nested_suspends == 1 && intel_suspends == 2 &&
	                intel_resumes == 2 && !hal_cfi_busy(),
	        "both commands resumed");
	CHECK(*intel_mem(at) == 0xff &&
	                !memcmp(intel_mem(at + CHIP_BLOCK), nested_data, sizeof(nested_data)),
	        "both commands finished");
	const struct hal_cfi_chip *c = flashmap_chip(at);
	CHECK(hal_cfi_lock_state(c, at) == 1 && hal_cfi_lock_state(c, at + CHIP_BLOCK) == 1,
	        "both blocks locked");
	good("nested operations");
}

static void stuck_writer(void) {
	int err = 0;
	on_sleep = NULL;
	intel_now += 5000;
	intel_stuck_next = true;
	CHECK(flashmap_program_beside(outer_off + CHIP_BLOCK, nested_data, sizeof(nested_data), &err) &&
	                err == HAL_CFI_ERR_TIMEOUT,
	        "nested timeout");
}

/* A timeout leaves the erase suspended. No D0 or lock command may follow. */
static int nested_timeout(void) {
	start();
	outer_off = CHIP_PART - flashmap_data()->start % CHIP_PART;
	flashmap_set_erase_suspend(true);
	on_sleep = stuck_writer;
	CHECK(flashmap_erase(outer_off) == HAL_CFI_ERR_BUSY && !on_sleep, "erase owner refused");
	CHECK(intel_suspends == 1 && !intel_resumes, "no ambiguous resume");
	refused_until_released(outer_off, "nested timeout");
	return failures != 0;
}

static void test_suspend_faults(void) {
	uint32_t at;
	int r;

	/* Suspended late: the poll makes it go on. */
	start();
	at = flashmap_data()->start;
	intel_suspend_us = 15000;
	const struct hal_cfi_chip *c = begin_erase(at);
	uint64_t t0 = intel_now;
	CHECK(hal_cfi_suspend(c, at) == HAL_CFI_ERR_TIMEOUT && intel_now - t0 < 11000, "unconfirmed");
	intel_now += 10000;
	CHECK(hal_cfi_poll(c, at) == 1 && intel_resumes == 1, "resumed by the poll");
	while ((r = hal_cfi_poll(c, at)) == 1)
		intel_now += 1000;
	CHECK(!r && !intel_busy() && !hal_cfi_busy(), "the erase ends: %d", r);
	good("a late suspend");

	/* The time it is suspended doesn't count to its limit; the time it ran before does. */
	start();
	at = flashmap_data()->start;
	intel_stuck_next = true;
	c = begin_erase(at);
	intel_now += 6000000;
	CHECK(hal_cfi_suspend(c, at) == 1, "suspended");
	intel_now += 60000000;
	CHECK(!hal_cfi_resume(c, at) && hal_cfi_poll(c, at) == 1, "goes on after a long stop");
	intel_now += 3000000;
	CHECK(hal_cfi_poll(c, at) == 1, "9 s of running");
	intel_now += 2000000;
	CHECK(hal_cfi_poll(c, at) == HAL_CFI_ERR_TIMEOUT, "11 s of running");
	CHECK(hal_cfi_settle() == HAL_CFI_ERR_BUSY && hal_cfi_busy(), "the chip is left alone");
	good("a time-out after a suspend");
	intel_release();
	CHECK(!hal_cfi_settle() && !hal_cfi_busy(), "settled");
}

/* A crash while the erase is suspended, or told to: it goes on to its end before EXIT is written. */
static void test_crash(void) {
	static const char text[] = "crash!";
	struct hal_cfi_crash out;

	for (int i = 0; i < 8; i++) {
		const bool late = i & 1, beside = i & 2, buffered = i & 4;
		start();
		uint32_t at = beside ? flashmap_data()->start + flashmap_data()->size - CHIP_BLOCK : flashmap_data()->start;
		uint32_t exit = fw89_board()->exit_start;
		CHECK(!beside || at / CHIP_PART == exit / CHIP_PART, "EXIT's partition");
		const struct hal_cfi_chip *c = begin_erase(at);
		intel_suspend_us = late ? 15000 : 20;
		*intel_mem(at) = 0;
		CHECK(hal_cfi_suspend(c, at) == (late ? HAL_CFI_ERR_TIMEOUT : 1), "suspend");
		CHECK(hal_cfi_crash_ready(c, 5000000, false, &out) == HAL_CFI_ERR_BUSY,
		        "refused without a panic");
		int err = hal_cfi_crash_program(c, exit, text, 6, !buffered, 5000000, true, &out);
		if (buffered) {
			CHECK(intel_buffer_words == 512, "complete 1 KiB EXIT buffer");
			for (unsigned j = 6; j < 1024; j++)
				CHECK(intel_mem(exit)[j] == 0xFF, "erased padding at %u", j);
		}
		CHECK(!err, "crash write: %s, step %u", hal_cfi_strerror(err), out.step);
		CHECK(!memcmp(intel_mem(exit), text, 6) && !intel_busy() && *intel_mem(at) == 0xFF,
		        "the erase ended and EXIT is written");
		good("a crash");
	}
}

int main(int argc, char **argv) {
	uint32_t from = argc > 1 ? strtoul(argv[1], NULL, 0) : 1, n = argc > 2 ? atoi(argv[2]) : 12;

	if (argc == 2 && !strcmp(argv[1], "load-restarts"))
		return test_load_restarts();
	if (argc == 2 && !strcmp(argv[1], "nested-timeout"))
		return nested_timeout();
	if (argc == 3 && !strcmp(argv[1], "panic"))
		return crash_in_program(atoi(argv[2]));
	test_basic();
	test_nested();
	test_programs();
	test_program_faults();
	test_suspend_faults();
	test_crash();
	for (uint32_t seed = from; seed < from + n && !failures; seed++)
		race(seed, seed % 4);
	/* Ends with a chip that only a restart brings back. */
	test_timeouts();
	if (failures)
		return 1;
	puts("PASS Intel/ST driver: basics, time-outs, reads beside an erase, a crash in one");
	return 0;
}
