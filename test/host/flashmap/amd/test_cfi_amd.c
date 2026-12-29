// SPDX-License-Identifier: MIT
/*
 * The NOR driver's AMD command set on the host (hal/src/cfi: cfi.c, cfi_amd.c and the real
 * hal_cfi_put of cfi_bus.c) with platform/flashmap, against amd_chip.c's model of the owner's S75
 * flash, two S29WS256N dies, under both installed and RAM-boot write bounds of the S75 and the C81:
 * probe, ID and banks; write-buffer programs split at the 64-byte buffer, word program, sector
 * erase, each with the datasheet's cycles; a DYB-protected sector read-only and never written;
 * DQ5, write-buffer abort and time-out with their resets; reads of the other banks while one is
 * busy; and hal_cfi_put stopping every cycle outside the program, erase and ID sequences, and
 * every Intel command that changes a chip outside the volumes. Installed images also: the crash
 * writer (cfi_crash.c) in EXIT, its sectors' DYBs, and what it must leave alone.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/flashmap.h>

#include "../../../../hal/src/cfi/cfi-internal.h"
#include "amd_chip.h"

#define UNLOCK1 0xAAAu
#define UNLOCK2 0x554u

jmp_buf amd_panic_jmp;
char amd_panic_msg[256];
static uint32_t g_now, g_tick = 7;
static int failures;

#define CHECK(cond, ...)                                \
	do {                                                \
		if (!(cond)) {                                  \
			failures++;                                 \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);                        \
			printf("\n");                               \
		}                                               \
	} while (0)

/* Set: the second clock read while this sector is busy comes 1 s late, the chip done meanwhile. */
static uint32_t g_held_off_at;
static int g_busy_reads;

uint32_t hal_stm_us(void) {
	if (g_held_off_at && amd_busy(g_held_off_at) && ++g_busy_reads == 2) {
		g_now += 1000000;
		amd_complete(g_held_off_at);
		g_held_off_at = 0;
		g_busy_reads = 0;
	}
	return g_now += g_tick;
}

uint64_t hal_time_us(void) {
	return g_now;
}

void hal_msleep(uint32_t ms) {
	g_now += ms * 1000;
}

void hal_sched_yield(void) {
}

void hal_sched_hold(bool on) {
	(void)on;
}

/* One thread: flashmap's write lock never waits. */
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
	vsnprintf(amd_panic_msg, sizeof(amd_panic_msg), fmt, ap);
	va_end(ap);
	longjmp(amd_panic_jmp, 1);
}

static const struct fw89_board_stock_ffs *volume(const char *name) {
	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		if (!strcmp(fw89_board()->stock_ffs[i].name, name))
			return &fw89_board()->stock_ffs[i];
	}
	return NULL;
}

static uint32_t region_start(const char *name) {
	for (unsigned i = 0; i < fw89_board()->region_count; i++) {
		if (!strcmp(fw89_board()->regions[i].name, name))
			return fw89_board()->regions[i].start;
	}
	return 0;
}

static uint32_t data_off(uint32_t addr) {
	return addr - flashmap_data()->start;
}

static bool cycle(unsigned i, uint32_t addr, uint16_t value) {
	return i < amd_nlog && amd_log[i].addr == addr && amd_log[i].value == value;
}

/* The cycles of the last operation in the log, from its first unlock. */
static void dump(unsigned from, unsigned n) {
	for (unsigned i = from; i < from + n && i < amd_nlog; i++)
		printf("  %08x <- %04x\n", amd_log[i].addr, amd_log[i].value);
}

static void test_probe(void) {
	struct hal_cfi_chip c;

	for (unsigned die = 0; die < AMD_DIES; die++) {
		uint32_t base = AMD_BASE + die * AMD_DIE_SIZE;
		amd_log_clear();
		CHECK(hal_cfi_probe(base, &c) == 0, "probe die %u", die);
		CHECK(c.base == base && c.size == AMD_DIE_SIZE, "die %u at %08x, %x bytes", die, c.base,
		        c.size);
		CHECK(c.vendor == 0x0001 && c.device == 0x227E && c.device2 == 0x2230,
		        "die %u id %04x:%04x:%04x", die, c.vendor, c.device, c.device2);
		CHECK(c.cmdset == HAL_CFI_CMDSET_AMD && c.buffer_size == 64, "cmdset %04x buffer %u",
		        c.cmdset, c.buffer_size);
		CHECK(c.nregions == 3 && c.region[0].count == 4 && c.region[0].size == 0x8000 &&
		                c.region[1].count == 254 && c.region[1].size == 0x20000 &&
		                c.region[2].count == 4 && c.region[2].size == 0x8000,
		        "erase regions");
		CHECK(c.nparts == 1 && c.part[0].count == 16 && c.part[0].size == AMD_BANK_SIZE,
		        "16 banks of 2 MiB: %u parts, %u x %x", c.nparts, c.part[0].count, c.part[0].size);
		CHECK(c.word_us == 64 && c.buffer_us == 512 && c.erase_ms == 1024, "typical times");
		/* 98 (CFI query at word 0x555), F0, then autoselect AA 55 90 and F0. */
		CHECK(cycle(0, base + UNLOCK1, 0x98) && cycle(1, base, 0xF0) &&
		                cycle(2, base + UNLOCK1, 0xAA) && cycle(3, base + UNLOCK2, 0x55) &&
		                cycle(4, base + UNLOCK1, 0x90) && cycle(5, base, 0xF0) && amd_nlog == 6,
		        "probe cycles (%u)", amd_nlog);
	}
	uint32_t start, size;
	CHECK(hal_cfi_partition(&c, AMD_BASE + AMD_DIE_SIZE + 0x00345678, &start, &size) == 0 &&
	                start == AMD_BASE + AMD_DIE_SIZE + 0x00200000 && size == AMD_BANK_SIZE,
	        "bank of an address");
	CHECK(hal_cfi_block(&c, AMD_BASE + 2 * AMD_DIE_SIZE - 0x10, &start, &size) == 0 &&
	                size == 0x8000,
	        "top sectors are 32 KiB");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
}

static void test_banks(void) {
	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &fw89_board()->stock_ffs[i];
		const char *shared = flashmap_shares_partition(v->start, v->size);
		CHECK(!shared, "%s shares a bank with %s", v->name, shared);
	}
	const char *shared = flashmap_shares_partition(0xA0060000u, 0x20000);
	CHECK(shared && !strcmp(shared, "EELITE"), "bank 0 holds EELITE: %s", shared ? shared : "-");
}

static void test_erase_program(void) {
	const struct fw89_board_stock_ffs *v = volume("FFS_0");
	const uint32_t block = fw89_board()->flash_block, sectors = block / 0x20000;
	uint32_t s = v->start + 5 * block, addr = s + 0x3E;
	uint8_t buf[300], back[300];

	for (unsigned i = 0; i < sizeof(buf); i++)
		buf[i] = (uint8_t)(i * 7 + 1);
	amd_log_clear();
	CHECK(flashmap_erase(data_off(s)) == 0, "erase");
	/* autoselect for the DYB (hal_cfi_unlock), then AA 55 80 AA 55 30 at the sector. */
	CHECK(cycle(0, s + UNLOCK1, 0xAA) && cycle(1, s + UNLOCK2, 0x55) && cycle(2, s + UNLOCK1, 0x90) &&
	                cycle(3, s, 0xF0) && cycle(4, s + UNLOCK1, 0xAA) && cycle(5, s + UNLOCK2, 0x55) &&
	                cycle(6, s + UNLOCK1, 0x80) && cycle(7, s + UNLOCK1, 0xAA) &&
	                cycle(8, s + UNLOCK2, 0x55) && cycle(9, s, 0x30) && amd_nlog == 10 * sectors,
	        "erase cycles");
	if (amd_nlog != 10 * sectors)
		dump(0, amd_nlog);
	CHECK(amd_erases == sectors, "%u erases", amd_erases);

	amd_log_clear();
	unsigned before = amd_buffer_programs;
	CHECK(flashmap_program(data_off(addr), buf, sizeof(buf)) == 0, "program");
	/* 0x3E..0x169 in 64-byte pages: 2 + 64 + 64 + 64 + 64 + 42 bytes. */
	CHECK(amd_buffer_programs - before == 6, "%u buffer programs", amd_buffer_programs - before);
	CHECK(cycle(4, s + UNLOCK1, 0xAA) && cycle(5, s + UNLOCK2, 0x55) && cycle(6, addr, 0x25) &&
	                cycle(7, addr, 0) && cycle(8, addr, buf[0] | buf[1] << 8) && cycle(9, s, 0x29),
	        "write-buffer cycles");
	CHECK(flashmap_read(data_off(addr), back, sizeof(back)) == 0 && !memcmp(back, buf, sizeof(buf)),
	        "read back");

	const struct hal_cfi_chip *c = NULL;
	struct hal_cfi_chip chip;
	CHECK(hal_cfi_probe(v->start & ~0xFFFFu, &chip) == 0, "probe");
	c = &chip;
	amd_log_clear();
	CHECK(hal_cfi_program_word(c, s + 0x400, 0x1234) == 0, "word program");
	CHECK(cycle(0, s + UNLOCK1, 0xAA) && cycle(1, s + UNLOCK2, 0x55) && cycle(2, s + UNLOCK1, 0xA0) &&
	                cycle(3, s + 0x400, 0x1234) && amd_nlog == 4,
	        "word program cycles");
	CHECK(amd_mem(s + 0x400)[0] == 0x34 && amd_mem(s + 0x400)[1] == 0x12, "word programmed");
	amd_log_clear();
	CHECK(!hal_cfi_program(c, s + 0x7040, buf, 64), "buffer away from sector start");
	CHECK(cycle(0, s + 0x4000 + UNLOCK1, 0xAA) && cycle(36, s + 0x4000, 0x29),
	        "unlock and confirm use the same command base");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
}

static void test_protected(void) {
	const struct fw89_board_stock_ffs *v = volume("FFS_1");
	uint32_t s = v->start + 3 * fw89_board()->flash_block;
	struct hal_cfi_chip c;
	uint8_t buf[64];

	memset(buf, 0x5A, sizeof(buf));
	CHECK(flashmap_protected(v->start, v->size) == 0, "FFS_1 unprotected");
	amd_set_dyb(s, true);
	CHECK(flashmap_protected(v->start, v->size) == 1, "one DYB-protected sector: %u",
	        flashmap_protected(v->start, v->size));
	CHECK(hal_cfi_probe(s & ~0xFFFFu, &c) == 0, "probe");
	CHECK(hal_cfi_lock_state(&c, s) == 1, "lock state");
	CHECK(hal_cfi_unlock(&c, s) == HAL_CFI_ERR_LOCKED, "unlock of a protected sector");
	unsigned programs = amd_buffer_programs, erases = amd_erases;
	amd_log_clear();
	CHECK(flashmap_program(data_off(s), buf, sizeof(buf)) == HAL_CFI_ERR_LOCKED, "program refused");
	CHECK(flashmap_erase(data_off(s)) == HAL_CFI_ERR_LOCKED, "erase refused");
	CHECK(amd_buffer_programs == programs && amd_erases == erases, "nothing sent");
	for (unsigned i = 0; i < amd_nlog && i < AMD_LOG_MAX; i++)
		CHECK(amd_log[i].value == 0xAA || amd_log[i].value == 0x55 || amd_log[i].value == 0x90 ||
		                amd_log[i].value == 0xF0,
		        "only autoselect: %04x", amd_log[i].value);
	/* Past hal_cfi_unlock the chip ignores the program and the erase: verify and blank check. */
	memset(amd_mem(s), 0, 2);
	CHECK(hal_cfi_program(&c, s + 0x100, buf, sizeof(buf)) == HAL_CFI_ERR_VERIFY, "program verify");
	CHECK(hal_cfi_erase(&c, s) == HAL_CFI_ERR_VERIFY, "erase blank check");
	amd_set_dyb(s, false);
	CHECK(hal_cfi_erase(&c, s) == 0, "erase once unprotected");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
}

static void test_failures(void) {
	const struct fw89_board_stock_ffs *v = volume("FFS_2");
	uint32_t s = v->start + 0x20000;
	struct hal_cfi_chip c;
	uint8_t buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};

	CHECK(hal_cfi_probe(s & ~0xFFFFu, &c) == 0, "probe");
	amd_inject_next = AMD_DQ5;
	amd_log_clear();
	CHECK(hal_cfi_program(&c, s, buf, sizeof(buf)) == HAL_CFI_ERR_PROGRAM, "DQ5 on a program");
	CHECK(amd_nlog && amd_log[amd_nlog - 1].value == 0xF0 && !amd_busy(s), "reset after DQ5");

	amd_inject_next = AMD_DQ5;
	CHECK(hal_cfi_erase(&c, s) == HAL_CFI_ERR_ERASE, "DQ5 on an erase");
	CHECK(!amd_busy(s), "reset after the erase's DQ5");

	amd_inject_next = AMD_ABORT;
	amd_log_clear();
	CHECK(hal_cfi_program(&c, s, buf, sizeof(buf)) == HAL_CFI_ERR_SEQUENCE, "write-buffer abort");
	unsigned n = amd_nlog;
	CHECK(n >= 3 && cycle(n - 3, s + UNLOCK1, 0xAA) && cycle(n - 2, s + UNLOCK2, 0x55) &&
	                cycle(n - 1, s + UNLOCK1, 0xF0) && !amd_busy(s),
	        "the abort's reset AA 55 F0");

	amd_inject_next = AMD_STUCK;
	CHECK(hal_cfi_program(&c, s, buf, sizeof(buf)) == HAL_CFI_ERR_TIMEOUT, "time-out");
	/* Still busy: nothing may be sent and no data read until it has ended. */
	CHECK(amd_busy(s) && hal_cfi_busy() && hal_cfi_settle() == HAL_CFI_ERR_BUSY, "busy after it");
	amd_log_clear();
	CHECK(hal_cfi_erase(&c, s) == HAL_CFI_ERR_BUSY && hal_cfi_lock_state(&c, s) == HAL_CFI_ERR_BUSY &&
	                hal_cfi_program(&c, s, buf, sizeof(buf)) == HAL_CFI_ERR_BUSY && !amd_nlog,
	        "refused while it may run");
	amd_complete(s);
	CHECK(hal_cfi_settle() == 0 && !hal_cfi_busy(), "settled once it ended");

	CHECK(hal_cfi_erase(&c, s) == 0 && hal_cfi_program(&c, s, buf, sizeof(buf)) == 0,
	        "works again");

	uint8_t padded[3 * AMD_PAGE];
	memset(padded, 0xff, sizeof(padded));
	padded[2 * AMD_PAGE - 1] = 0x42;
	unsigned before = amd_buffer_programs;
	CHECK(hal_cfi_program(&c, s + AMD_PAGE, padded, sizeof(padded)) == 0,
	        "program last byte in middle page");
	CHECK(amd_buffer_programs == before + 1 &&
	                !memcmp(amd_mem(s + AMD_PAGE), padded, sizeof(padded)),
	        "only the changed page programmed");
	amd_log_clear();
	CHECK(hal_cfi_program(&c, s + AMD_PAGE, padded, sizeof(padded)) == 0 && !amd_nlog,
	        "matching pages need no command");
	padded[2 * AMD_PAGE - 1] = 0xff;
	CHECK(hal_cfi_program(&c, s + AMD_PAGE, padded, sizeof(padded)) == HAL_CFI_ERR_VERIFY,
	        "FF padding over programmed data must still fail verification");

	CHECK(hal_cfi_erase(&c, s) == 0, "erase before the held-off program");
	amd_inject_next = AMD_STUCK;
	g_held_off_at = s;
	CHECK(hal_cfi_program(&c, s, buf, sizeof(buf)) == 0, "a program held off past its time-out");
	CHECK(g_held_off_at == 0 && !amd_busy(s), "held off once");
	CHECK(hal_cfi_suspend(&c, s) == HAL_CFI_ERR_PARAM && hal_cfi_resume(&c, s) == HAL_CFI_ERR_PARAM,
	        "no suspend without a live erase");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
}

static void test_read_while_write(void) {
	const struct fw89_board_stock_ffs *v = volume("FFS_0");
	struct hal_cfi_chip c;
	uint32_t s = v->start, eelite = 0xA0040000u;

	amd_mem(eelite)[0] = 0x42;
	amd_mem(eelite)[1] = 0x00;
	CHECK(hal_cfi_probe(s & ~0xFFFFu, &c) == 0, "probe");
	CHECK(hal_cfi_erase_start(&c, s) == 0, "erase start");
	CHECK(amd_busy(s), "busy");
	CHECK(amd_chip_read(eelite) == 0x0042, "EELITE reads array data while /data's bank erases");
	int r;
	while ((r = hal_cfi_poll(&c, s)) == 1)
		;
	CHECK(r == 0, "poll %d", r);
}

static uint32_t now(void) {
	return g_now;
}

static void test_erase_suspend(void) {
	uint32_t base = volume("FFS_0")->start, at = base + 0x20000;
	struct hal_cfi_chip c;
	uint8_t data[64] = {0x55};
	CHECK(!hal_cfi_probe(base, &c) && (c.features & HAL_CFI_FEAT_ERASE_SUSPEND) &&
	                c.program_in_erase,
	        "PRI erase suspend");
	amd_clock_us = now;
	*amd_mem(base) = 0;
	memset(amd_mem(at), 0xff, sizeof(data));
	CHECK(!hal_cfi_erase_start(&c, base), "start erase");
	amd_log_clear();
	CHECK(hal_cfi_suspend(&c, base) == 1 && hal_cfi_busy() && cycle(0, base, 0xB0),
	        "erase suspended");
	CHECK(hal_cfi_program_start(&c, base, data, sizeof(data)) == HAL_CFI_ERR_BUSY,
	        "exclude erasing sector");
	CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "nested program");
	CHECK(hal_cfi_program_access(base, 2, true) == HAL_CFI_WAIT &&
	                hal_cfi_program_access(at, 2, true) == HAL_CFI_WAIT &&
	                hal_cfi_program_access(base + 0x40000, 2, true) == HAL_CFI_WAIT,
	        "no ambiguous nested B0 on AMD");
	int err;
	while ((err = hal_cfi_program_poll()) == 1)
		;
	CHECK(!err && !hal_cfi_program_next() && hal_cfi_busy(), "program done, erase pending");
	amd_log_clear();
	CHECK(!hal_cfi_resume(&c, base) && cycle(0, base, 0x30), "resume outer erase");
	while ((err = hal_cfi_poll(&c, base)) == 1)
		;
	CHECK(!err && !hal_cfi_busy() && *amd_mem(base) == 0xff &&
	                !memcmp(amd_mem(at), data, sizeof(data)),
	        "both finished");
	amd_inject_next = AMD_FINISH_ON_SUSPEND;
	CHECK(!hal_cfi_erase_start(&c, base), "erase completion race");
	amd_log_clear();
	CHECK(hal_cfi_suspend(&c, base) == HAL_CFI_ERR_BUSY && !hal_cfi_poll(&c, base) && amd_nlog == 1,
	        "no resume after completion");
	CHECK(!amd_bad, "the model refused: %s", amd_bad_what);
	amd_clock_us = NULL;
}

static void test_program_suspend(void) {
	uint32_t base = volume("FFS_0")->start;
	uint32_t at = base + 0x1040, other = base ^ 0x20000u;
	struct hal_cfi_chip c;
	uint8_t data[64] = {0x42};
	CHECK(!hal_cfi_probe(base, &c) && (c.features & HAL_CFI_FEAT_PROGRAM_SUSPEND),
	        "PRI program suspend");
	amd_clock_us = now;
	for (unsigned i = 0; i < 2; i++, at += AMD_PAGE) {
		amd_inject_next = i ? AMD_FINISH_ON_SUSPEND : AMD_OK;
		CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "program launch");
		CHECK(hal_cfi_program_access(base, 2, true) == HAL_CFI_WAIT, "target sector excluded");
		CHECK(hal_cfi_program_access(base ^ AMD_BANK_SIZE, 2, true) == HAL_CFI_READ,
		        "another bank");
		amd_log_clear();
		CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_SUSPENDED, "B0");
		CHECK(amd_chip_read(other) == (amd_mem(other)[0] | amd_mem(other)[1] << 8),
		        "array in the same bank");
		hal_cfi_program_resume();
		CHECK(amd_nlog == 2 && cycle(0, at, 0xB0) && cycle(1, at, 0x30), "resume at target");
		int err;
		while ((err = hal_cfi_program_poll()) == 1)
			;
		CHECK(!err && !hal_cfi_program_next() && !memcmp(amd_mem(at), data, sizeof(data)),
		        "completed program");
	}

	/* A steady DQ6 before B0 means completion. After B0 it is ambiguous. Also make
	 * sure the reader leaves errors found by this status check for the writer. */
	CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "completion before B0");
	amd_complete(at);
	amd_log_clear();
	CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_WAIT && !amd_nlog,
	        "no suspend after completion");
	CHECK(!hal_cfi_program_poll() && !hal_cfi_program_next(), "consumed completion");
	for (unsigned i = 0; i < 2; i++) {
		at += AMD_PAGE;
		amd_inject_next = i ? AMD_ABORT : AMD_DQ5;
		CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "failing program");
		amd_log_clear();
		CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_WAIT, "failed before B0");
		CHECK(hal_cfi_program_poll() == (i ? HAL_CFI_ERR_SEQUENCE : HAL_CFI_ERR_PROGRAM),
		        "writer saw the program error");
		CHECK(!hal_cfi_busy() && !amd_busy(at) && amd_nlog == (i ? 3u : 1u),
		        "only the error reset was sent");
	}

	/* A reader must leave a still toggling bank alone. The writer sees it settle
	 * after the reader's deadline, resumes once and verifies the program. */
	at += AMD_PAGE;
	amd_inject_next = AMD_LATE_SUSPEND;
	g_now = UINT32_MAX - 120;
	CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "late suspend");
	amd_log_clear();
	CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_SUSPEND_TIMEOUT &&
	                amd_nlog == 1 && cycle(0, at, 0xB0), "no premature resume");
	CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_WAIT, "no second suspend");
	int err;
	while ((err = hal_cfi_program_poll()) == 1)
		;
	CHECK(!err && !hal_cfi_program_next() && amd_nlog == 2 && cycle(1, at, 0x30) &&
	                !memcmp(amd_mem(at), data, sizeof(data)), "late suspend recovered");
	/* Both positive identification and the PRI capability are required. */
	for (unsigned i = 0; i < 2; i++) {
		struct hal_cfi_chip unsupported = c;
		if (i)
			unsupported.device2 = 0x2218;
		else
			unsupported.features &= ~HAL_CFI_FEAT_PROGRAM_SUSPEND;
		at += AMD_PAGE;
		CHECK(hal_cfi_program_start(&unsupported, at, data, sizeof(data)) == 1, "program");
		amd_log_clear();
		CHECK(hal_cfi_program_access(other, 2, true) == HAL_CFI_WAIT && !amd_nlog,
		        "no B0 without both ID and PRI");
		while ((err = hal_cfi_program_poll()) == 1)
			;
		CHECK(!err && !hal_cfi_program_next(), "completed without suspend");
	}
	amd_clock_us = NULL;
	CHECK(!amd_bad && !amd_early, "suspend: %s", amd_bad_what);
}

/* The first look at the status comes 4 us after a buffer program and an erase, as the stock's. */
static void test_first_look(void) {
	const struct fw89_board_stock_ffs *v = volume("FFS_0");
	struct hal_cfi_chip c;
	uint32_t s = v->start + 0x20000;
	uint8_t buf[128];

	memset(buf, 0x5A, sizeof(buf));
	CHECK(hal_cfi_probe(s & ~0xFFFFu, &c) == 0, "probe");
	amd_clock_us = now;
	g_tick = 1;
	amd_early = 0;
	int err = hal_cfi_erase(&c, s);
	CHECK(err == 0 && !amd_early, "erase: %s, %u early looks", hal_cfi_strerror(err), amd_early);
	amd_complete(s);
	amd_early = 0;
	err = hal_cfi_erase_start(&c, s);
	int r = hal_cfi_poll(&c, s);
	CHECK(err == 0 && r == 1 && !amd_early, "started erase: poll %d, %u early looks", r, amd_early);
	while ((r = hal_cfi_poll(&c, s)) == 1)
		;
	CHECK(r == 0, "poll %d", r);
	amd_complete(s);
	amd_early = 0;
	err = hal_cfi_program(&c, s, buf, sizeof(buf));
	CHECK(err == 0 && !amd_early, "program: %s, %u early looks", hal_cfi_strerror(err), amd_early);
	amd_complete(s);
	CHECK(!memcmp(amd_mem(s), buf, sizeof(buf)), "programmed");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
	amd_clock_us = NULL;
	g_tick = 7;
}

/* One cycle through the real hal_cfi_put: true if it panicked. */
static bool refused(uint32_t addr, uint16_t value) {
	if (setjmp(amd_panic_jmp))
		return true;
	hal_cfi_put(addr, value);
	return false;
}

/* The phone stops at a refusal (hal_panic); the next case starts from a reset chip and guard. */
static void stopped(void) {
	amd_init(false);
	CHECK(!refused(AMD_BASE, 0xF0) && !refused(AMD_BASE + AMD_DIE_SIZE, 0xF0), "reset");
	amd_log_clear();
}

struct sequence {
	const char *what;
	unsigned n;
	struct {
		uint32_t addr; /* S + offset, or E + offset for EELITE */
		uint16_t value;
	} cycle[10];
};

#define S 0x0u
#define E 0x80000000u

static void test_guard(void) {
	const uint32_t s = volume("FFS_0")->start + 0x40000;
	/* The kept region in the same die: each die follows its own sequence. */
	const uint32_t kept = s < AMD_BASE + AMD_DIE_SIZE ? 0xA0040000u : region_start("EEFULL");
	static const uint16_t after_unlock[] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x88, 0xB0,
	                                        0xC0, 0xC6, 0xD0, 0xE0, 0x29, 0x1234};
	static const uint16_t alone[] = {0x30, 0xB0, 0x55, 0x80, 0xA0, 0x25, 0x29, 0x0000, 0x1234};
#define UNLOCK {S + UNLOCK1, 0xAA}, {S + UNLOCK2, 0x55}
	static const struct sequence sequences[] = {
	        {"word program setup in a kept region", 3, {{E + UNLOCK1, 0xAA}, {E + UNLOCK2, 0x55}, {E + UNLOCK1, 0xA0}}},
	        {"write-buffer load in a kept region", 3, {{E + UNLOCK1, 0xAA}, {E + UNLOCK2, 0x55}, {E, 0x25}}},
	        {"erase setup in a kept region", 3, {{E + UNLOCK1, 0xAA}, {E + UNLOCK2, 0x55}, {E + UNLOCK1, 0x80}}},
	        {"word program data into a kept region", 4, {UNLOCK, {S + UNLOCK1, 0xA0}, {E, 0x1234}}},
	        {"sector erase of a kept region", 6, {UNLOCK, {S + UNLOCK1, 0x80}, UNLOCK, {E, 0x30}}},
	        {"chip erase", 6, {UNLOCK, {S + UNLOCK1, 0x80}, UNLOCK, {S + UNLOCK1, 0x10}}},
	        {"erase with other cycles", 6, {UNLOCK, {S + UNLOCK1, 0x80}, UNLOCK, {S + UNLOCK1, 0x60}}},
	        {"a 513-word write-buffer load", 4, {UNLOCK, {S, 0x25}, {S, 0x0200}}},
	        {"a write-buffer word in a kept region", 5, {UNLOCK, {S, 0x25}, {S, 1}, {E, 0}}},
	        {"write-buffer confirm in a kept region", 6, {UNLOCK, {S, 0x25}, {S, 0}, {S, 0xFFFF}, {E, 0x29}}},
	        {"write-buffer without its confirm", 6, {UNLOCK, {S, 0x25}, {S, 0}, {S, 0xFFFF}, {S, 0x30}}},
	};
#undef UNLOCK

	stopped();
	for (size_t i = 0; i < sizeof(after_unlock) / sizeof(after_unlock[0]); i++) {
		CHECK(!refused(s + UNLOCK1, 0xAA) && !refused(s + UNLOCK2, 0x55), "unlock");
		CHECK(refused(s + UNLOCK1, after_unlock[i]), "%04x after the unlock cycles",
		        after_unlock[i]);
		CHECK(amd_nlog == 2 && amd_bad == 0, "%04x: the chip got %u cycles (%s)", after_unlock[i],
		        amd_nlog, amd_bad_what);
		stopped();
	}
	for (size_t i = 0; i < sizeof(alone) / sizeof(alone[0]); i++) {
		CHECK(refused(s + UNLOCK1, alone[i]), "%04x alone", alone[i]);
		CHECK(amd_nlog == 0, "%04x alone reached the chip", alone[i]);
		stopped();
	}
	for (size_t i = 0; i < sizeof(sequences) / sizeof(sequences[0]); i++) {
		const struct sequence *q = &sequences[i];
		for (unsigned k = 0; k < q->n; k++) {
			uint32_t a = q->cycle[k].addr;
			a = (a & E ? kept : s) + (a & ~E);
			bool last = k == q->n - 1, r = refused(a, q->cycle[k].value);
			CHECK(r == last, "%s: cycle %u (%04x at %08x) %s", q->what, k, q->cycle[k].value, a,
			        r ? "refused" : "accepted");
			if (r)
				break;
		}
		CHECK(amd_nlog == q->n - 1 && amd_bad == 0, "%s: the chip got %u cycles (%s)", q->what,
		        amd_nlog, amd_bad_what);
		stopped();
	}
	/* Every store went through a lifted window, which was write-protected again after it. */
	CHECK(amd_ebu_buscon[4] & (1u << 31) && amd_ebu_buscon[2] & (1u << 31),
	        "the windows are write-protected again");

	/* flash-refuse: every region and every volume edge refused, nothing sent. */
	struct flashmap_refusal r[64];
	amd_log_clear();
	unsigned n = flashmap_refusals(r, 64);
#ifdef FW89_RAMBOOT
	CHECK(n >= fw89_board()->region_count, "flash-refuse tries %u ranges", n);
#else
	/* The data region is writable for ordinary operations, even below FFS_0. */
	CHECK(n + 1 == fw89_board()->region_count, "flash-refuse tries %u ranges", n);
	CHECK(hal_cfi_writable(0xA1800000, 2), "installed data region");
#endif
	for (unsigned i = 0; i < n; i++)
		CHECK(r[i].err == HAL_CFI_ERR_REFUSED, "flash-refuse at %08x: %d", r[i].addr, r[i].err);
	CHECK(amd_nlog == 0, "flash-refuse sent %u cycles", amd_nlog);
}

/* Before the probe marks a window AMD, hal_cfi_put applies the Intel/ST rule. */
static void test_intel_rule(void) {
	for (uint16_t value = 0; value < 0x100; value++) {
		bool harmless = value == 0xFF || value == 0x98 || value == 0x90 || value == 0x70 ||
		                value == 0x50;
		if (harmless)
			continue;
		CHECK(refused(0xA0040000u, value), "Intel %02x to EELITE", value);
		CHECK(refused(0xA1800000u - 2, value), "Intel %02x below the volumes", value);
	}
	CHECK(amd_nlog == 0 && amd_bad == 0, "nothing reached the chip");
}

/* The installer's block, every sector protected: its DYB clears and sets, no other sector's. */
static void test_apps_dyb(struct hal_cfi_chip *c) {
	const uint32_t block = 0xA0C80000, size = 0x20000;

	amd_log_clear();
#ifdef FW89_RAMBOOT
	(void)c;
	CHECK(hal_cfi_apps_open(block, size) == HAL_CFI_ERR_REFUSED, "no apps area in a RAM boot");
#else
	CHECK(hal_cfi_apps_dyb(c, block, false) == HAL_CFI_ERR_REFUSED, "closed");
	CHECK(!hal_cfi_apps_open(block, size), "open");
	uint32_t excluded[] = {AMD_BASE, 0xA0040000, 0xA0080000, block - size, block + size, block + 2,
	        volume("FFS_0")->start};
	for (unsigned i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++)
		CHECK(hal_cfi_apps_dyb(c, excluded[i], false) == HAL_CFI_ERR_REFUSED, "excluded %08x",
		        excluded[i]);
	CHECK(hal_cfi_clear_stock_dyb(c, block) == HAL_CFI_ERR_REFUSED, "not a stock volume's");
	c->device2++;
	CHECK(hal_cfi_apps_dyb(c, block, false) == HAL_CFI_ERR_REFUSED, "unknown part");
	c->device2--;
	CHECK(!amd_nlog, "no cycles outside the open block");

	CHECK(hal_cfi_unlock(c, block) == HAL_CFI_ERR_LOCKED, "protected at first");
	CHECK(!hal_cfi_apps_dyb(c, block, false) && !hal_cfi_unlock(c, block), "cleared");
	CHECK(hal_cfi_lock_state(c, block - size) == 1 && hal_cfi_lock_state(c, block + size) == 1,
	        "the neighbours stay protected");
	CHECK(!hal_cfi_apps_dyb(c, block, true) && hal_cfi_unlock(c, block) == HAL_CFI_ERR_LOCKED,
	        "protected again");
	amd_set_ppb(block);
	CHECK(hal_cfi_apps_dyb(c, block, false) == HAL_CFI_ERR_LOCKED, "a PPB stays");
	CHECK(!hal_cfi_apps_dyb(c, block, true), "set again under the PPB");
	CHECK(!hal_cfi_apps_open(0, 0), "close");
	amd_log_clear();
	CHECK(hal_cfi_apps_dyb(c, block, true) == HAL_CFI_ERR_REFUSED && !amd_nlog, "closed again");
#endif
}

static void test_all_protected(void) {
	amd_init(true);
	amd_ebu_addrsel[6] = amd_ebu_addrsel[2];
	CHECK(flashmap_init() == 0, "flashmap_init");
	unsigned total = 0, cleared;
	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &fw89_board()->stock_ffs[i];
		unsigned sectors = 0;
		for (uint32_t a = v->start; a < v->start + v->size; a += amd_sector_size(a))
			sectors++;
		CHECK(flashmap_protected(v->start, v->size) == sectors, "%s: %u of %u sectors protected",
		        v->name, flashmap_protected(v->start, v->size), sectors);
		CHECK(!flashmap_prepare_stock(v->start, v->size, &cleared) && cleared == sectors,
		        "%s: clear all %u sectors", v->name, sectors);
		total += cleared;
		CHECK(!flashmap_prepare_stock(v->start, v->size, &cleared) && !cleared,
		        "%s: no second clear", v->name);
	}
	/* As many as each stock unprotects there (doc/hw/nor-flash.md fact 34, doc/hw/board-c81.md). */
	const unsigned expected = FW89_IMAGE_HAS_C81 ? 249 : 290;
	CHECK(total == expected, "expected %u physical sectors, got %u", expected, total);
	const struct fw89_board_stock_ffs *v = volume("FFS_0");
	uint32_t lowest = v->start;
	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++)
		if (fw89_board()->stock_ffs[i].start < lowest)
			lowest = fw89_board()->stock_ffs[i].start;
	amd_set_ppb(v->start);
	amd_set_dyb(v->start, true);
	amd_set_dyb(v->start + 0x20000, true);
	CHECK(flashmap_prepare_stock(v->start, v->size, &cleared) == 1 && cleared == 1,
	        "PPB stays protected, adjacent DYB clears");
	CHECK(flashmap_protected(v->start, v->size) == 1, "volume must remain read-only");
	struct hal_cfi_chip c;
	/* 0xA3F80000 is a spare block of the S75 and in the C81's EEFULL; the C81 has gaps around FFS_1. */
	uint32_t excluded[] = {AMD_BASE, 0xA0040000, 0xA0060000, 0xA1800000, lowest - 0x20000,
	        v->start + 2, 0xA3F80000, region_start("EEFULL"), fw89_board()->exit_start,
	        FW89_IMAGE_HAS_C81 ? 0xA39C0000 : AMD_BASE, FW89_IMAGE_HAS_C81 ? 0xA3F00000 : AMD_BASE};
	for (unsigned i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
		CHECK(!hal_cfi_probe(AMD_BASE + (excluded[i] - AMD_BASE) / AMD_DIE_SIZE * AMD_DIE_SIZE, &c),
		        "probe for bounds");
		amd_log_clear();
		CHECK(hal_cfi_clear_stock_dyb(&c, excluded[i]) == HAL_CFI_ERR_REFUSED, "excluded %08x",
		        excluded[i]);
		CHECK(!amd_nlog, "no cycles for %08x", excluded[i]);
	}
	CHECK(!hal_cfi_probe(AMD_BASE + (v->start - AMD_BASE) / AMD_DIE_SIZE * AMD_DIE_SIZE, &c),
	        "the volume's die");
	amd_log_clear();
	c.device2++;
	CHECK(hal_cfi_clear_stock_dyb(&c, v->start) == HAL_CFI_ERR_REFUSED, "unknown part");
	CHECK(!amd_nlog, "no cycles outside bounds");
	CHECK(!hal_cfi_probe(AMD_BASE, &c), "first die");
	test_apps_dyb(&c);
	CHECK(!amd_erases && !amd_buffer_programs && !amd_word_programs && !amd_bad,
	        "no program, erase or bad cycles: %s", amd_bad_what);
}

#ifndef FW89_RAMBOOT
static unsigned g_served;

bool hal_pmic_wdt_poll_sram(void) {
	g_served++;
	return false;
}

/* The DYB entries in the log, and whether each went to a sector of EXIT. */
static unsigned dyb_entries(void) {
	const struct fw89_board *b = fw89_board();
	unsigned n = 0;
	for (unsigned i = 0; i < amd_nlog && i < AMD_LOG_MAX; i++) {
		if (amd_log[i].value != 0xE0 || i < 2 || amd_log[i - 1].value != 0x55)
			continue;
		n++;
		CHECK(amd_log[i].addr >= b->exit_start && amd_log[i].addr - b->exit_start < b->exit_size,
		        "DYB entry at %08x", amd_log[i].addr);
	}
	return n;
}

/* Last in the process: the panic takes the bus away from the interrupted writer. */
static void crash_in_suspend(void) {
	struct hal_cfi_crash out;
	struct hal_cfi_chip c;
	uint32_t at = volume("FFS_2")->start, exit = fw89_board()->exit_start;
	uint8_t data[AMD_PAGE] = {0x44};
	amd_init(false);
	CHECK(!flashmap_init() && !hal_cfi_probe(at, &c), "panic flash probe");
	amd_clock_us = now;
	CHECK(hal_cfi_program_start(&c, at, data, sizeof(data)) == 1, "start before panic");
	CHECK(hal_cfi_program_access(at ^ 0x20000u, 2, true) == HAL_CFI_SUSPENDED,
	        "suspended before panic");
	amd_log_clear();
	CHECK(hal_cfi_crash_program(&c, exit, data, 6, true, 1000000, false, &out) ==
	                HAL_CFI_ERR_BUSY && !amd_nlog, "only a panic may take over");
	CHECK(!hal_cfi_crash_program(&c, exit, data, 6, true, 1000000, true, &out),
	        "panic during program suspend");
	CHECK(cycle(0, at, 0x30) && !amd_busy(at) && !memcmp(amd_mem(at), data, sizeof(data)) &&
	                !memcmp(amd_mem(exit), data, 6), "resume then write EXIT");
	CHECK(!amd_bad && !amd_early, "panic: %s", amd_bad_what);
}

static void test_crash(bool protected) {
	const uint32_t exit = fw89_board()->exit_start, eefull = region_start("EEFULL"),
	               sector = amd_sector_size(exit), exit_end = exit + fw89_board()->exit_size;
	const uint32_t busy = volume("FFS_2")->start;
	static uint8_t before[0x40000];
	const uint8_t buf[16] = "crash report 01";
	struct hal_cfi_chip c, low;
	struct hal_cfi_crash h;

	amd_init(protected);
	amd_ebu_addrsel[6] = amd_ebu_addrsel[2];
	CHECK(flashmap_init() == 0, "flashmap_init");
	CHECK(!hal_cfi_probe(AMD_BASE + AMD_DIE_SIZE, &c) && !hal_cfi_probe(AMD_BASE, &low), "probe");
	CHECK(hal_cfi_exit_known(&c), "a known part");
	memset(amd_mem(eefull), 0x5A, sizeof(before));
	memcpy(before, amd_mem(eefull), sizeof(before));

	amd_log_clear();
	CHECK(!hal_cfi_crash_ready(&c, 1000000, true, &h) && !dyb_entries(), "ready");
	CHECK(!hal_cfi_crash_program(&c, exit + 0x20, buf, 16, true, 1000000, true, &h),
	        "program: step %u", h.step);
	CHECK(!memcmp(amd_mem(exit + 0x20), buf, 16) && amd_mem(exit + 0x30)[0] == 0xFF, "written");
	CHECK(dyb_entries() == (protected ? 2 : 0), "%u DYB entries", dyb_entries());
	for (uint32_t a = exit; a < exit_end; a += amd_sector_size(a))
		CHECK(hal_cfi_lock_state(&c, a) == protected, "%08x as it was", a);

	/* Only bits that go to zero, in one sector, in EXIT; nothing sent otherwise. */
	uint8_t cleared[16], other[16];
	memset(cleared, 0, sizeof(cleared));
	memset(other, 0xFF, sizeof(other));
	CHECK(!hal_cfi_crash_program(&c, exit + 0x20, cleared, 2, true, 1000000, true, &h), "clear bits");
	amd_log_clear();
	unsigned words = amd_word_programs;
	CHECK(hal_cfi_crash_program(&c, exit + 0x20, other, 16, true, 1000000, true, &h) ==
	                HAL_CFI_ERR_DIRTY,
	        "bits can't be set");
	const struct {
		uint32_t addr, len;
	} outside[] = {{exit - 16, 16}, {exit - 8, 16}, {eefull, 16}, {exit_end - 8, 16},
	        {exit + sector - 8, 16}, {busy, 16}, {0xA0040000, 16}, {0xA0080000, 16}};
	for (unsigned i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
		amd_log_clear();
		CHECK(hal_cfi_crash_program(&c, outside[i].addr, buf, outside[i].len, true, 1000000, true,
		              &h) == HAL_CFI_ERR_REFUSED &&
		                !amd_nlog,
		        "%08x", outside[i].addr);
	}
	CHECK(hal_cfi_crash_program(&low, exit, buf, 16, true, 1000000, true, &h) == HAL_CFI_ERR_NOCHIP,
	        "the other die");
	CHECK(hal_cfi_crash_program(&c, exit + 0x40, buf, 16, false, 1000000, true, &h) ==
	                HAL_CFI_ERR_PARAM,
	        "words only");
	c.device2++;
	CHECK(!hal_cfi_exit_known(&c) && hal_cfi_exit_erase(&c) &&
	                hal_cfi_crash_program(&c, exit + 0x40, buf, 16, true, 1000000, true, &h) ==
	                        HAL_CFI_ERR_NOCHIP,
	        "unknown part");
	c.device2--;
	CHECK(words == amd_word_programs && !amd_erases, "nothing written");
	CHECK(hal_cfi_crash_program(&c, exit + 0x40, buf, 16, true, 1000000, true, &h) == 0, "the next");
	CHECK(!refused(exit + UNLOCK1, 0xAA) && !refused(exit + UNLOCK2, 0x55) &&
	                refused(exit + UNLOCK1, 0xA0) && !refused(exit, 0xF0),
	        "EXIT is closed between the calls");
	CHECK(cfi_exit_dyb(&c, exit, false) == HAL_CFI_ERR_REFUSED, "its DYBs too");

	/* /data erases in the same die: outside a panic try again later, in one wait for the end. */
	amd_set_dyb(busy, false);
	CHECK(!hal_cfi_erase_start(&c, busy) && amd_busy(busy), "erase running");
	CHECK(hal_cfi_crash_program(&c, exit + 0x50, buf, 16, true, 1000000, false, &h) ==
	                HAL_CFI_ERR_BUSY,
	        "not now");
	g_served = 0;
	CHECK(!hal_cfi_crash_program(&c, exit + 0x50, buf, 16, true, 1000000, true, &h) && g_served,
	        "after the erase, the watchdog served");
	CHECK(!memcmp(amd_mem(exit + 0x50), buf, 16) && !amd_busy(busy), "both done");
	while (hal_cfi_poll(&c, busy) == 1)
		;
	amd_inject_next = AMD_STUCK;
	CHECK(!hal_cfi_erase_start(&c, busy), "an erase that never ends");
	uint32_t t = g_now;
	int err = hal_cfi_crash_program(&c, exit + 0x60, buf, 16, true, 1000000, true, &h);
	CHECK(err == HAL_CFI_ERR_BUSY && h.step == HAL_CFI_CRASH_WAIT && g_now - t < 3000000,
	        "given up: %s at step %u after %u us", hal_cfi_strerror(err), h.step, g_now - t);
	amd_complete(busy);
	while (hal_cfi_poll(&c, busy) == 1)
		;
	amd_inject_next = AMD_DQ5;
	CHECK(hal_cfi_crash_program(&c, exit + 0x60, buf, 16, true, 1000000, true, &h) ==
	                        HAL_CFI_ERR_PROGRAM &&
	                hal_cfi_lock_state(&c, exit) == protected,
	        "a failed word, the sector protected as before");

	CHECK(!memcmp(before, amd_mem(eefull), sizeof(before)), "EEFULL as it was");
	CHECK(!hal_cfi_exit_erase(&c), "erase");
	for (uint32_t a = exit; a < exit_end; a += amd_sector_size(a))
		CHECK(amd_mem(a)[0] == 0xFF && amd_mem(a + amd_sector_size(a) - 1)[0] == 0xFF &&
		                hal_cfi_lock_state(&c, a) == protected,
		        "%08x blank, as protected as before", a);
	CHECK(!memcmp(before, amd_mem(eefull), sizeof(before)), "EEFULL after the erase");

	amd_set_ppb(exit);
	words = amd_word_programs;
	CHECK(hal_cfi_crash_program(&c, exit, buf, 16, true, 1000000, true, &h) == HAL_CFI_ERR_LOCKED &&
	                h.step == HAL_CFI_CRASH_UNLOCK && words == amd_word_programs,
	        "a PPB stays");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
}
#endif

#ifndef FW89_RAMBOOT
/* A fault at any cycle of any of the driver's sequences: the crash writer still writes, and the flash
 * holds what it held or the whole of what was being written. */
static void test_crash_in_sequence(void) {
	enum { PROTECTED, ID, DYB, WORD, BUFFER, SECTOR, OPS };
	static const char *const names[] = {"query", "id", "dyb", "word", "buffer", "erase"};
	const uint32_t exit = fw89_board()->exit_start, at = volume("FFS_2")->start,
	               span = amd_sector_size(at);
	static uint8_t data[64], erased[0x20000];
	struct hal_cfi_chip c, probed;
	struct hal_cfi_crash h;

	memset(erased, 0xFF, sizeof(erased));
	for (unsigned i = 0; i < sizeof(data); i++)
		data[i] = (uint8_t)(i * 7 + 1);
	for (volatile int op = 0; op < OPS; op++) {
		volatile unsigned faults = 0;
		for (volatile unsigned n = 1; n < 60; n++) {
			for (volatile int after = 0; after < 2; after++) {
				amd_init(false);
				CHECK(flashmap_init() == 0 && !hal_cfi_probe(AMD_BASE + AMD_DIE_SIZE, &c), "probe");
				if (op == SECTOR)
					memset(amd_mem(at), 0x5A, span);
				amd_any_cycle = false;
				amd_fault_in = n;
				amd_fault_after = after;
				if (!setjmp(amd_panic_jmp)) {
					switch (op) {
						case PROTECTED: hal_cfi_lock_state(&c, at); break;
						case ID: hal_cfi_probe(AMD_BASE + AMD_DIE_SIZE, &probed); break;
						case DYB: hal_cfi_clear_stock_dyb(&c, at); break;
						case WORD: hal_cfi_program(&c, at, data, 2); break;
						case BUFFER: hal_cfi_program(&c, at, data, sizeof(data)); break;
						default: hal_cfi_erase_start(&c, at); break;
					}
					amd_fault_in = 0;
					continue;
				}
				faults++;
				amd_any_cycle = true;
				int err = hal_cfi_crash_program(&c, exit, data, 16, true, 1000000, true, &h);
				CHECK(!err && !memcmp(amd_mem(exit), data, 16), "%s, cycle %u%s: %s at step %u",
				        names[op], n, after ? " done" : "", hal_cfi_strerror(err), h.step);
				CHECK(amd_mem(exit + 16)[0] == 0xFF && !amd_bad, "%s, cycle %u: %s", names[op], n,
				        amd_bad_what);
				const uint8_t *m = amd_mem(at);
				const unsigned len = op == WORD ? 2 : sizeof(data);
				bool same = op == SECTOR ? m[0] == 0x5A && !memcmp(m, m + 1, span - 1)
				                         : !memcmp(m, erased, span);
				bool done = op == SECTOR ? !memcmp(m, erased, span)
				                         : !memcmp(m, data, len) &&
				                                   !memcmp(m + len, erased, span - len);
				CHECK(same || (done && op >= WORD), "%s, cycle %u%s: a cell changed", names[op], n,
				        after ? " done" : "");
				amd_any_cycle = false;
				CHECK(!hal_cfi_crash_program(&c, exit + 16, data, 16, true, 1000000, true, &h) &&
				                !h.recovered,
				        "the next one ordinary");
			}
		}
		CHECK(faults >= 6, "%s: %u faults", names[op], faults);
	}
	amd_fault_in = 0;
	amd_init(false);
}

/* The driver's own guard follows the border flashmap finds (D154). */
static void test_border(void) {
	const uint32_t block = fw89_board()->flash_block, end = fw89_board()->data_start + fw89_board()->data_size;
	static const uint32_t borders[] = {0xA1000000, 0xA1400000, 0xA1E00000};

	CHECK(!hal_cfi_writable(fw89_board()->data_start, 2), "closed at the start");
	CHECK(hal_cfi_apps_open(0xA0800000, block) == HAL_CFI_ERR_REFUSED, "and the apps area");
	for (unsigned i = 0; i < 3; i++) {
		const uint32_t at = borders[i];
		amd_init(false);
		for (uint32_t a = at; a < end; a += block)
			memcpy(amd_mem(a + (fw89_board_is(FW89_PHONE_S75) ? 0 : block - 32)),
			        "FFS_0\0\0\0\1\0\0\0\xf0\xff\xff\xff", 16);
		CHECK(flashmap_init() == 0 && flashmap_data()->start == at, "border %08x", at);
		CHECK(hal_cfi_writable(at, block) && !hal_cfi_writable(at - 2, 2) &&
		              !hal_cfi_writable(at - 2, 4) && hal_cfi_writable(end - 2, 2) &&
		              !hal_cfi_writable(end - 2, 4), "/data from %08x", at);
		CHECK(!hal_cfi_apps_open(at - block, block), "the last block below it");
		CHECK(!hal_cfi_apps_open(0, 0), "close");
		CHECK(hal_cfi_apps_open(at, block) == HAL_CFI_ERR_REFUSED, "the first above it");
		CHECK(hal_cfi_apps_open(at - block, 2 * block) == HAL_CFI_ERR_REFUSED, "across it");
	}
	CHECK(hal_cfi_data_open(fw89_board()->apps_min - block) == HAL_CFI_ERR_REFUSED &&
	              hal_cfi_data_open(fw89_board()->apps_max + block) == HAL_CFI_ERR_REFUSED &&
	              hal_cfi_data_open(0xA1000002) == HAL_CFI_ERR_REFUSED, "outside the board's limits");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
	amd_init(false);
}
#endif

#ifndef FW89_RAMBOOT
static uint32_t g_open_block;
static unsigned g_opened;

/* The apps area as the MMU has it: a cycle to a block that isn't open is the phone's data abort. */
static int open_block(uint32_t block, size_t size) {
	CHECK(!g_open_block && size == fw89_board()->flash_block, "one block at a time");
	g_open_block = block;
	g_opened++;
	amd_log_clear();
	return 0;
}

static void close_block(uint32_t block, size_t size) {
	CHECK(block == g_open_block, "%08x closed, %08x open", block, g_open_block);
	CHECK(amd_nlog, "%08x opened for nothing", block);
	for (unsigned i = 0; i < amd_nlog && i < AMD_LOG_MAX; i++)
		CHECK(amd_log[i].addr - block < size, "a cycle at %08x with %08x open", amd_log[i].addr,
		        block);
	amd_log_clear();
	g_open_block = 0;
}

static int refuse_block(uint32_t block, size_t size) {
	(void)block;
	(void)size;
	return -1;
}

/* Drive sizes asks the blocks below the border for their protection, each mapped for it. */
static void test_unprotected_from(void) {
	const uint32_t block = fw89_board()->flash_block, lowest = 0xA1000000;

	amd_init(false);
	CHECK(flashmap_init() == 0, "flashmap_init");
	const uint32_t start = flashmap_data()->start;
	g_opened = 0;
	CHECK(flashmap_unprotected_from(lowest, open_block, close_block) == lowest, "none protected");
	CHECK(g_opened == (start - lowest) / block, "%u blocks opened", g_opened);
	CHECK(flashmap_unprotected_from(lowest, refuse_block, close_block) == start, "no mapping");
	amd_set_dyb(lowest + 5 * block, true);
	CHECK(flashmap_unprotected_from(lowest, open_block, close_block) == lowest, "a DYB can go");
	CHECK(hal_cfi_lock_state(flashmap_chip(lowest), lowest + 5 * block) == 1, "the question clears none");
	CHECK(amd_bad == 0, "the model refused: %s", amd_bad_what);
	amd_init(false);
}

static bool protected_at(uint32_t a) {
	return hal_cfi_lock_state(flashmap_chip(a), a) == 1;
}

/* Every sector is protected but those of [start, end), and those are not. */
static void only_open(uint32_t start, uint32_t end, const char *what) {
	unsigned wrong = 0;
	uint32_t first = 0;
	for (uint32_t a = AMD_BASE + 0x1000000; a < AMD_BASE + 2 * AMD_DIE_SIZE; a += amd_sector_size(a))
		if (protected_at(a) == (a >= start && a < end)) {
			wrong++;
			first = first ? first : a;
		}
	CHECK(!wrong, "%s: %u sectors, the first %08x", what, wrong, first);
}

/* FW89's own disk on a part that starts with every sector protected: all of the data region is
 * unprotected, also what no stock volume had, and nothing beside it, wherever the border goes. */
static void test_own_disk(void) {
	const struct fw89_board *b = fw89_board();
	const uint32_t block = b->flash_block, end = b->data_start + b->data_size;
	struct hal_cfi_chip c;
	unsigned cleared;

	amd_init(true);
	amd_ebu_addrsel[6] = amd_ebu_addrsel[2];
	CHECK(flashmap_init() == 0, "flashmap_init");
	const uint32_t start = flashmap_data()->start, low = 0xA1000000, high = 0xA1E00000;
	CHECK(flashmap_held(start, end - start) == 0, "no sector is known to stay protected");
	only_open(0, 0, "at the start");
	CHECK(!flashmap_prepare_disk(start, end - start, &cleared) && cleared, "the disk");
	only_open(start, end, "the disk");

	/* A larger apps area, then a smaller one. */
	CHECK(!flashmap_protect_again(start, high - start) && !flashmap_move_border(high), "up");
	only_open(high, end, "a larger apps area");
	CHECK(!hal_cfi_probe(AMD_BASE, &c), "probe");
	amd_log_clear();
	CHECK(hal_cfi_disk_dyb(&c, high - 0x20000, false) == HAL_CFI_ERR_REFUSED && !amd_nlog,
	        "the apps area's sector");
	CHECK(!flashmap_move_border(low) && !flashmap_prepare_disk(low, end - low, &cleared), "down");
	only_open(low, end, "a smaller apps area");

	const uint32_t excluded[] = {AMD_BASE, 0xA0040000, 0xA0080000, low - 0x20000, low + 2,
	        region_start("EEFULL"), b->exit_start};
	for (unsigned i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
		CHECK(!hal_cfi_probe(excluded[i] < AMD_BASE + AMD_DIE_SIZE ? AMD_BASE : AMD_BASE + AMD_DIE_SIZE,
		              &c), "probe");
		amd_log_clear();
		CHECK(hal_cfi_disk_dyb(&c, excluded[i], false) == HAL_CFI_ERR_REFUSED &&
		              hal_cfi_disk_dyb(&c, excluded[i], true) == HAL_CFI_ERR_REFUSED && !amd_nlog,
		        "excluded %08x", excluded[i]);
	}

	/* A PPB: all or none, and the borders below it are no longer offered. */
	CHECK(!flashmap_protect_again(low, end - low), "closed");
	only_open(0, 0, "closed");
	const uint32_t held = low + 5 * block;
	amd_set_ppb(held);
	CHECK(flashmap_held(low, end - low) == 0, "not known yet");
	CHECK(flashmap_prepare_disk(low, end - low, &cleared) == 1, "one stays protected");
	only_open(0, 0, "refused");
	CHECK(flashmap_held(low, end - low) == 1, "known now");
	CHECK(!flashmap_move_border(high) && !flashmap_held(high, end - high), "above it");
	CHECK(flashmap_unprotected_from(low, open_block, close_block) == held + block, "from above it");
	CHECK(!amd_erases && !amd_buffer_programs && !amd_word_programs && !amd_bad,
	        "no program, erase or bad cycles: %s", amd_bad_what);

	/* The stock's volumes first, then Erase drives for the whole region. */
	amd_init(true);
	amd_ebu_addrsel[6] = amd_ebu_addrsel[2];
	CHECK(flashmap_init() == 0, "flashmap_init");
	unsigned volumes = 0, sectors = 0;
	for (unsigned i = 0; i < b->stock_ffs_count; i++) {
		CHECK(!flashmap_prepare_stock(b->stock_ffs[i].start, b->stock_ffs[i].size, &cleared), "stock");
		volumes += cleared;
	}
	for (uint32_t a = start; a < end; a += amd_sector_size(a))
		sectors++;
	CHECK(!flashmap_prepare_disk(start, end - start, &cleared) && cleared == sectors - volumes,
	        "%u more, not %u", cleared, sectors - volumes);
	only_open(start, end, "after the stock's");

	/* A part that starts unprotected isn't protected by a change of the border. */
	amd_init(false);
	CHECK(flashmap_init() == 0, "flashmap_init");
	CHECK(!flashmap_prepare_disk(start, end - start, &cleared) && !cleared, "nothing to clear");
	amd_log_clear();
	CHECK(!flashmap_protect_again(start, high - start) && !amd_nlog, "nothing to set");
	amd_init(false);
}
#endif

int main(void) {
	amd_init(false);
	test_intel_rule();
#ifndef FW89_RAMBOOT
	test_border();
	test_unprotected_from();
	test_own_disk();
#endif
	CHECK(flashmap_init() == 0, "flashmap_init");
	test_probe();
	test_banks();
	test_erase_program();
	test_protected();
	test_failures();
	test_read_while_write();
	test_erase_suspend();
	test_program_suspend();
	test_first_look();
	test_guard();
	test_all_protected();
#ifndef FW89_RAMBOOT
	test_crash(true);
	test_crash(false);
	test_crash_in_sequence();
#endif

	/* Cold boot maps CS2 for burst reads and CS6 for asynchronous commands. */
	amd_init(false);
	amd_ebu_addrsel[6] = amd_ebu_addrsel[2];
	CHECK(flashmap_init() == 0, "burst flashmap_init");
	test_probe();
	test_erase_program();
	CHECK(amd_bad == 0 && (amd_ebu_buscon[6] & (1u << 31)), "CS6 protected after commands");
#ifndef FW89_RAMBOOT
	crash_in_suspend();
#endif
	if (failures) {
		printf("%d failures\n", failures);
		return 1;
	}
	printf("cfi amd: ok\n");
	return 0;
}
