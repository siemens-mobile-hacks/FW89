/* SPDX-License-Identifier: MIT */
/* What the data regions of both phone families share above the NOR driver (flash_ops.h). */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>

#include <platform/flash_ops.h>

/* An erase that a read suspended goes on REST_US after the last such read, or STOP_US after the
 * suspend at the latest, and runs for RUN_US before another read may suspend it. */
#define REST_US 1000u
#define STOP_US 8000u
#define RUN_US  4000u
/* Bound each copy and the retries if the operation changes under it. */
#define BESIDE_BYTES 2048u
#define BESIDE_TRIES 4u

/* Where the CPU sees flash; the host tests map it to a RAM copy. */
#ifndef FLASHMAP_PTR
#define FLASHMAP_PTR(addr) ((const void *)(uintptr_t)(addr))
#endif

static uint32_t g_ops;
static volatile uint32_t g_epoch;
static bool g_program, g_program_suspend_failed;
static struct flashmap_program_stats g_program_stats;
enum read_result { READ_NOW, READ_LATER, READ_WAITS, READ_COPIED };
static uint64_t g_busy_us;
static uint32_t g_lo, g_hi;

/*
 * The erase under way, for reads beside it (doc/storage.md, "Reading while a block is erased").
 * Changed with hal_sched_hold(). g_epoch counts the changes: bytes copied between two looks at the
 * same epoch are good.
 */
static struct {
	enum { ERASE_NONE, ERASE_RUNS, ERASE_SUSPENDED, ERASE_ENDED } state;
	const struct hal_cfi_chip *chip;
	uint32_t block, block_size, part, part_size;
	uint32_t since, read_at; /* when it began to run or was suspended, and the last read */
	int err;                 /* ERASE_ENDED: how */
	unsigned suspends;
} g_erase;
static bool g_suspend_on, g_suspend_failed;
static uint32_t g_min_erase_us;
static struct flashmap_erase_stats g_erase_stats;

void flashmap_get_stats(struct flashmap_stats *stats) {
	stats->ops = g_ops;
	stats->busy_us = g_busy_us;
	stats->lo = g_lo;
	stats->hi = g_hi;
	stats->now_us = hal_time_us();
}

void flashmap_reset_stats(void) {
	g_program_stats = (struct flashmap_program_stats){0};
	g_ops = 0;
	g_busy_us = 0;
	g_lo = g_hi = 0;
}

void flashmap_set_min_busy(uint32_t us) {
	hal_cfi_set_min_busy(us);
}

void flashmap_set_min_erase(uint32_t us) {
	g_min_erase_us = us;
}

void flash_ops_init(void) {
	g_program_suspend_failed = false;
	g_suspend_failed = false;
}

void flash_count(uint32_t addr, uint32_t len, uint64_t since) {
	g_busy_us += hal_time_us() - since;
	g_ops++;
	if (!g_lo || addr < g_lo)
		g_lo = addr;
	if (addr + len - 1 > g_hi)
		g_hi = addr + len - 1;
}

void flashmap_get_program_stats(struct flashmap_program_stats *stats) {
	*stats = g_program_stats;
	stats->suspend_failed = g_program_suspend_failed;
}

/* Publish only confirmed commands. No reader can issue B0 during setup, verification,
 * relock or a change of buffer. A normal buffer is shorter than the OS tick, so let a
 * ready peer run immediately and sleep only for unusually slow commands. */
int flash_program_range(const struct hal_cfi_chip *c, uint32_t addr, const void *src, size_t len) {
	int err = hal_cfi_program_start(c, addr, src, len);
	while (err == 1) {
		uint32_t since = hal_stm_us();
		hal_sched_hold(true);
		g_program = true;
		g_epoch++;
		g_program_stats.commands++;
		hal_sched_hold(false);
		bool yielded = false;
		do {
			hal_sched_hold(true);
			err = hal_cfi_program_poll();
			if (err != 1) {
				g_program = false;
				g_epoch++;
			}
			hal_sched_hold(false);
			if (err == 1) {
				if (!yielded) {
					yielded = true;
					g_program_stats.yields++;
					hal_sched_yield();
				} else if (hal_stm_us() - since > 4000u) {
					hal_msleep(1);
				}
			}
		} while (err == 1);
		if (!err)
			err = hal_cfi_program_next();
	}
	return err;
}

/* The reader resumes a program itself. Bound the copy to one piece with interrupts enabled
 * and preemption held, so neither a slow reader nor a stream of them can strand the writer. */
static enum read_result beside_program(uint32_t addr, void *buf, uint32_t len) {
	uint32_t start = hal_stm_us();
	enum hal_cfi_access access = hal_cfi_program_access(addr, len, !g_program_suspend_failed);
	if (access == HAL_CFI_READ)
		return READ_NOW;
	if (access == HAL_CFI_SUSPEND_TIMEOUT)
		g_program_suspend_failed = true;
	if (access != HAL_CFI_SUSPENDED)
		return READ_WAITS;
	memcpy(buf, FLASHMAP_PTR(addr), len);
	hal_cfi_program_resume();
	uint32_t elapsed = hal_stm_us() - start;
	g_program_stats.suspends++;
	if (elapsed > g_program_stats.longest_us)
		g_program_stats.longest_us = elapsed;
	return READ_COPIED;
}

static void erase_state(int state, uint32_t now) {
	g_erase.state = state;
	g_erase.since = g_erase.read_at = now;
	g_epoch++;
}

/* The erase as the thread that does it sees it: 1 while it goes on. */
static int erase_step(void) {
	uint32_t now = hal_stm_us();
	int err = 1;

	switch (g_erase.state) {
		case ERASE_SUSPENDED:
			if (now - g_erase.read_at < REST_US && now - g_erase.since < STOP_US)
				return 1;
			err = hal_cfi_resume(g_erase.chip, g_erase.block);
			if (err)
				break;
			erase_state(ERASE_RUNS, hal_stm_us());
			return 1;
		case ERASE_ENDED:
			err = g_erase.err;
			break;
		default:
			err = hal_cfi_poll(g_erase.chip, g_erase.block);
			break;
	}
	if (err != 1)
		erase_state(ERASE_NONE, now);
	return err;
}

/* One erase that reads may go beside. An AMD chip's poll reads the whole sector at the end, and no
 * reader changes the state of its erase: other threads run meanwhile. */
int flash_erase_block(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
	uint32_t part, part_size, t0 = hal_stm_us();
	bool hold = c->cmdset != HAL_CFI_CMDSET_AMD;

	if (hal_cfi_partition(c, start, &part, &part_size))
		return HAL_CFI_ERR_PARAM;
	if (g_min_erase_us)
		hal_cfi_set_min_busy(g_min_erase_us);
	hal_sched_hold(true);
	int err = hal_cfi_erase_start(c, start);
	if (!err) {
		g_erase.chip = c;
		g_erase.block = start;
		g_erase.block_size = size;
		g_erase.part = part;
		g_erase.part_size = part_size;
		g_erase.suspends = 0;
		erase_state(ERASE_RUNS, hal_stm_us());
	}
	hal_sched_hold(false);
	if (!err)
		err = 1;
	while (err == 1) {
		if (hold)
			hal_sched_hold(true);
		err = erase_step();
		if (hold)
			hal_sched_hold(false);
		if (err == 1 && hal_stm_us() - t0 > 2000)
			hal_msleep(1);
	}
	if (g_min_erase_us)
		hal_cfi_set_min_busy(0);
	g_erase_stats = (struct flashmap_erase_stats){.ms = (hal_stm_us() - t0) / 1000u,
	        .suspends = g_erase.suspends, .suspend_failed = g_suspend_failed};
	return err;
}

/* Whether [addr, addr + len) reads as data now, and the epoch that holds for. */
static enum read_result beside(uint32_t addr, void *buf, uint32_t len, uint32_t *epoch) {
	enum read_result r = READ_WAITS;

	hal_sched_hold(true);
	uint32_t now = hal_stm_us();
	if (g_program) {
		r = beside_program(addr, buf, len);
	} else if (g_erase.state == ERASE_NONE || (addr < g_erase.block + g_erase.block_size &&
	                                           g_erase.block < addr + len)) {
		/* Not beside one, or in the block itself. */
	} else if (addr + len <= g_erase.part || addr >= g_erase.part + g_erase.part_size) {
		r = READ_NOW;
	} else {
		if (g_erase.state == ERASE_RUNS && g_suspend_on && !g_suspend_failed) {
			if (now - g_erase.since < RUN_US) {
				r = READ_LATER;
			} else {
				int err = hal_cfi_suspend(g_erase.chip, g_erase.block);
				if (err == 1) {
					erase_state(ERASE_SUSPENDED, hal_stm_us());
					g_erase.suspends++;
				} else if (err == HAL_CFI_ERR_TIMEOUT) {
					g_suspend_failed = true;
				} else if (err != HAL_CFI_ERR_PARAM) {
					g_erase.err = err;
					erase_state(ERASE_ENDED, hal_stm_us());
				}
			}
		}
		if (g_erase.state == ERASE_SUSPENDED || g_erase.state == ERASE_ENDED) {
			g_erase.read_at = hal_stm_us();
			r = READ_NOW;
		}
	}
	*epoch = g_epoch;
	hal_sched_hold(false);
	return r;
}

bool flash_read_beside(uint32_t addr, void *buf, size_t len) {
	uint8_t *to = buf;
	unsigned tries = 0;

	while (len) {
		uint32_t n = len < BESIDE_BYTES ? len : BESIDE_BYTES, epoch;
		enum read_result r = beside(addr, to, n, &epoch);
		if (r == READ_WAITS)
			return false;
		if (r == READ_LATER) {
			hal_msleep(1);
			continue;
		}
		if (r == READ_NOW) {
			memcpy(to, FLASHMAP_PTR(addr), n);
			__asm__ volatile("" ::: "memory");
			if (g_epoch != epoch) {
				if (++tries == BESIDE_TRIES)
					return false;
				continue;
			}
			if (g_program)
				g_program_stats.parallel++;
		}
		addr += n;
		to += n;
		len -= n;
	}
	return true;
}

void flashmap_set_erase_suspend(bool on) {
	g_suspend_on = on;
}

void flashmap_get_erase_stats(struct flashmap_erase_stats *stats) {
	*stats = g_erase_stats;
}

_Static_assert(FLASHMAP_ERR_REFUSED == HAL_CFI_ERR_REFUSED, "flashmap.h's copy");

unsigned flash_refusal(const struct hal_cfi_chip *c, struct flashmap_refusal *out, unsigned n,
        unsigned max, uint32_t addr, uint32_t len) {
	static const uint16_t ones[2] = {0xFFFF, 0xFFFF};

	if (n == max || !c || len > sizeof(ones) || hal_cfi_writable(addr, len))
		return n;
	out[n] = (struct flashmap_refusal){addr, len, hal_cfi_program(c, addr, ones, len)};
	return n + 1;
}
