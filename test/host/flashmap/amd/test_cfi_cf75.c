// SPDX-License-Identifier: MIT
/*
 * The NOR driver as the SGOLD image has it (CFI_S66) on the CF75's Spansion S29WS256N, against
 * amd_chip.c's model: the protection, program and erase cycles beside those of the CF75's own stock
 * (doc/hw/sgold-flash.md, "CF75: Spansion"), and that no other protection command ever leaves: the
 * model counts one, a lock register, PPB or PPB lock bit cycle among them, in amd_bad.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "../../../../hal/src/cfi/cfi-internal.h"
#include "amd_chip.h"

#define FFS    0xA1200000u
#define SECTOR 0x20000u
#define APPS   0xA0220000u
#define EXIT   0xA1FA0000u

jmp_buf amd_panic_jmp;
char amd_panic_msg[256];
static uint32_t g_now;
static int failures;

#define CHECK(cond)                                                          \
	do {                                                                     \
		if (!(cond)) {                                                       \
			failures++;                                                      \
			printf("FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #cond, amd_bad_what); \
		}                                                                    \
	} while (0)

uint32_t hal_stm_us(void) {
	return g_now += 7;
}

void hal_msleep(uint32_t ms) {
	g_now += ms * 1000;
}

bool hal_pmic_wdt_poll_sram(void) {
	return false;
}

const struct fw89_board *fw89_board(void) {
	return NULL; /* the SGOLD rules come from the storage alone */
}

void hal_panic(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(amd_panic_msg, sizeof(amd_panic_msg), fmt, ap);
	va_end(ap);
	longjmp(amd_panic_jmp, 1);
}

static bool refused(uint32_t addr, uint16_t value) {
	if (setjmp(amd_panic_jmp))
		return true;
	hal_cfi_put(addr, value);
	return false;
}

static bool logged(const struct amd_cycle *want, unsigned n, unsigned from) {
	for (unsigned i = 0; i < n; i++)
		if (from + i >= amd_nlog || amd_log[from + i].addr != want[i].addr ||
		        amd_log[from + i].value != want[i].value)
			return false;
	return true;
}

/* A009590C: unlock, E0, A0, the value, 90, 0. */
static bool dyb_written(uint32_t s, uint16_t value) {
	const struct amd_cycle want[] = {{s + 0xAAA, 0xAA}, {s + 0x554, 0x55}, {s + 0xAAA, 0xE0},
	        {s, 0xA0}, {s, value}, {s, 0x90}, {s, 0}};
	for (unsigned i = 0; i < amd_nlog; i++)
		if (logged(want, 7, i))
			return true;
	return false;
}

static void test_volumes(const struct hal_cfi_chip *c) {
	const uint32_t s = FFS + SECTOR;
	uint8_t data[64];

	/* Closed: not one protection cycle. */
	amd_log_clear();
	CHECK(hal_cfi_clear_stock_dyb(c, s) == HAL_CFI_ERR_REFUSED && !amd_nlog);
	const uint32_t runs[][2] = {{FFS, 0xA1D00000u}, {0xA1F00000u, 0xA1F80000u},
	        {0xA1D00000u, 0xA1F00000u}};
	hal_cfi_sgold_volumes(runs, 3);
	/* BCORE, EELITE, FW89's windows, the table, the copy block, EXIT and EEFULL stay closed. */
	const uint32_t closed[] = {0xA0000000u, 0xA0020000u, 0xA0080000u, 0xA0200000u, 0xA0840000u,
	        FFS - SECTOR, 0xA1F80000u, 0xA1FA0000u, 0xA1FC0000u, 0xA1FE0000u, s + 2};
	for (unsigned i = 0; i < sizeof(closed) / sizeof(closed[0]); i++)
		CHECK(hal_cfi_clear_stock_dyb(c, closed[i]) == HAL_CFI_ERR_REFUSED && !amd_nlog);

	CHECK(hal_cfi_unlock(c, s) == HAL_CFI_ERR_LOCKED && hal_cfi_lock_state(c, s) == 1);
	amd_log_clear();
	CHECK(!hal_cfi_clear_stock_dyb(c, s) && dyb_written(s, 1));
	CHECK(!hal_cfi_unlock(c, s) && !hal_cfi_lock(c, s) && !hal_cfi_lock_state(c, s));
	CHECK(hal_cfi_lock_state(c, s - SECTOR) == 1 && hal_cfi_lock_state(c, s + SECTOR) == 1);

	/* A0201898 */
	const struct amd_cycle erase[] = {{s + 0xAAA, 0xAA}, {s + 0x554, 0x55}, {s + 0xAAA, 0x80},
	        {s + 0xAAA, 0xAA}, {s + 0x554, 0x55}, {s, 0x30}};
	amd_log_clear();
	CHECK(!hal_cfi_erase(c, s) && logged(erase, 6, 0));
	/* A0201430 */
	memset(data, 0x35, sizeof(data));
	const struct amd_cycle load[] = {{s + 0xAAA, 0xAA}, {s + 0x554, 0x55}, {s + 64, 0x25},
	        {s + 64, 31}, {s + 64, 0x3535}};
	amd_log_clear();
	CHECK(!hal_cfi_program(c, s + 64, data, sizeof(data)) && logged(load, 5, 0));
	CHECK(amd_nlog == 37 && amd_log[36].addr == s && amd_log[36].value == 0x29);
	CHECK(!memcmp(amd_mem(s + 64), data, sizeof(data)));

	/* A0095214 clears 14 low bits, including bits 12 and 13. */
	amd_log_clear();
	CHECK(!hal_cfi_program(c, s + 0x7040, data, sizeof(data)));
	CHECK(amd_nlog == 37 && amd_log[0].addr == s + 0x4AAA &&
	        amd_log[36].addr == s + 0x4000 && amd_log[36].value == 0x29);

	amd_set_ppb(s + SECTOR);
	CHECK(hal_cfi_clear_stock_dyb(c, s + SECTOR) == HAL_CFI_ERR_LOCKED);

	/* The lock register, the PPBs, the PPB lock bit, a password, the Secured Silicon sector and the
	 * configuration register. */
	const uint16_t never[] = {0x40, 0xC0, 0x50, 0x60, 0x88, 0xD0, 0xE0, 0x20};
	for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
		CHECK(!refused(s + 0xAAA, 0xAA) && !refused(s + 0x554, 0x55) && refused(s + 0xAAA, never[i]));
		CHECK(!refused(s, 0xF0));
	}
	/* FW89's own disk takes the volumes' place. */
	const uint32_t disk[][2] = {{0xA0040000u, 0xA0080000u}, {0xA1400000u, 0xA1FA0000u}};
	hal_cfi_sgold_disk(disk, 2);
	CHECK(hal_cfi_clear_stock_dyb(c, FFS) == HAL_CFI_ERR_REFUSED);
	CHECK(!hal_cfi_clear_stock_dyb(c, 0xA0040000u) && !hal_cfi_clear_stock_dyb(c, 0xA1F80000u));
	CHECK(hal_cfi_clear_stock_dyb(c, EXIT) == HAL_CFI_ERR_REFUSED);
	CHECK(hal_cfi_clear_stock_dyb(c, 0xA1FC0000u) == HAL_CFI_ERR_REFUSED);
}

static void test_apps(const struct hal_cfi_chip *c) {
	CHECK(hal_cfi_apps_dyb(c, APPS, false) == HAL_CFI_ERR_REFUSED);
	CHECK(!hal_cfi_apps_open(APPS, SECTOR) && hal_cfi_unlock(c, APPS) == HAL_CFI_ERR_LOCKED);
	amd_log_clear();
	CHECK(!hal_cfi_apps_dyb(c, APPS, false) && dyb_written(APPS, 1) && !hal_cfi_erase(c, APPS));
	CHECK(hal_cfi_apps_dyb(c, APPS + SECTOR, false) == HAL_CFI_ERR_REFUSED);
	amd_log_clear();
	CHECK(!hal_cfi_apps_dyb(c, APPS, true) && dyb_written(APPS, 0) && hal_cfi_lock_state(c, APPS));
	hal_cfi_apps_open(0, 0);
}

/* EXIT, in a partition with the disk's end and EEFULL. */
static void test_crash_log(const struct hal_cfi_chip *c) {
	const uint8_t text[16] = "crash report 01";
	struct hal_cfi_crash h;

	const uint32_t disk = EXIT - SECTOR;
	static uint8_t eefull[0x40000];

	memset(amd_mem(EXIT + SECTOR), 0x5A, sizeof(eefull));
	memset(eefull, 0x5A, sizeof(eefull));
	CHECK(hal_cfi_crash_program(c, EXIT, text, 16, true, 1000000, true, &h) && !amd_word_programs);
	hal_cfi_exit_region(c, EXIT, SECTOR);
	CHECK(!hal_cfi_exit_erase(c) && hal_cfi_lock_state(c, EXIT) == 1);
	CHECK(!hal_cfi_crash_program(c, EXIT, text, 16, true, 1000000, true, &h));
	CHECK(!memcmp(amd_mem(EXIT), text, 16) && hal_cfi_lock_state(c, EXIT) == 1);
	CHECK(hal_cfi_crash_program(c, EXIT - 16, text, 16, true, 1000000, true, &h) ==
	        HAL_CFI_ERR_REFUSED);
	CHECK(hal_cfi_crash_program(c, EXIT + SECTOR, text, 16, true, 1000000, true, &h) ==
	        HAL_CFI_ERR_REFUSED);

	/* The disk erases beside it: outside a panic later, at one after the erase. */
	memset(amd_mem(disk), 0, 16);
	CHECK(!hal_cfi_lock_state(c, disk) && !hal_cfi_erase_start(c, disk) && amd_busy(disk));
	CHECK(hal_cfi_crash_program(c, EXIT + 16, text, 16, true, 1000000, false, &h) == HAL_CFI_ERR_BUSY);
	CHECK(!hal_cfi_crash_program(c, EXIT + 16, text, 16, true, 1000000, true, &h) && !amd_busy(disk));
	CHECK(!memcmp(amd_mem(EXIT + 16), text, 16) && *amd_mem(disk) == 0xFF);
	CHECK(hal_cfi_lock_state(c, EXIT) == 1 && !hal_cfi_lock_state(c, disk));
	while (hal_cfi_poll(c, disk) == 1)
		;
	/* CF75 resumes at the exact program address before it can use EXIT. */
	CHECK(refused(disk, 0xB0) && refused(disk, 0x30));
	CHECK(hal_cfi_program_start(c, disk + 64, text, sizeof(text)) == 1);
	CHECK(hal_cfi_program_access(disk - SECTOR, 16, true) == HAL_CFI_SUSPENDED);
	CHECK(refused(disk, 0x30));
	CHECK(!hal_cfi_crash_program(c, EXIT + 32, text, 16, true, 1000000, true, &h));
	CHECK(!memcmp(amd_mem(disk + 64), text, 16) && !memcmp(amd_mem(EXIT + 32), text, 16));
	CHECK(!memcmp(amd_mem(EXIT + SECTOR), eefull, sizeof(eefull)));
	hal_cfi_exit_region(NULL, 0, 0);
}

static void test_probe_errors(void) {
	struct hal_cfi_chip c;

	amd_log_clear();
	amd_inject_next = AMD_NO_QUERY;
	CHECK(hal_cfi_probe(FFS, &c) == HAL_CFI_ERR_NOCHIP);
	CHECK(amd_nlog == 1 && amd_log[0].value == 0x98);
	CHECK(!cfi_in_sequence() && !hal_cfi_sgold_die(&c));
	amd_log_clear();
	amd_inject_next = AMD_UNKNOWN_CMDSET;
	CHECK(hal_cfi_probe(FFS, &c) == HAL_CFI_ERR_NOCHIP);
	CHECK(amd_nlog == 2 && amd_log[0].value == 0x98 && amd_log[1].value == 0xFF);
	CHECK(!cfi_in_sequence() && !hal_cfi_sgold_die(&c));
}

int main(void) {
	struct hal_cfi_chip c;

	amd_init(true);
	amd_ebu_addrsel[2] = amd_ebu_addrsel[6] = 0; /* one die */
	test_probe_errors();
	CHECK(!hal_cfi_probe(FFS, &c) && hal_cfi_sgold_die(&c));
	struct hal_cfi_chip other = c;
	other.base = 0xA2000000u;
	CHECK(hal_cfi_sgold_die(&other));
	other.device2 = 0x2218;
	CHECK(!hal_cfi_sgold_die(&other));
	other.base = c.base;
	CHECK(!hal_cfi_sgold_die(&other) && hal_cfi_clear_stock_dyb(&other, FFS) == HAL_CFI_ERR_REFUSED);
	other = (struct hal_cfi_chip){.base = 0xA2000000u, .size = 0x2000000, .vendor = 0x89,
	        .device = 0x881C, .cmdset = HAL_CFI_CMDSET_INTEL_EXT};
	CHECK(hal_cfi_sgold_die(&other));
	other.device = 0x880D;
	CHECK(hal_cfi_sgold_die(&other));
	other.device = 0x8819;
	CHECK(hal_cfi_sgold_die(&other));
	other.vendor = 0x20;
	CHECK(!hal_cfi_sgold_die(&other));
	other.vendor = 0x89;
	other.base = 0xA0000000u;
	CHECK(!hal_cfi_sgold_die(&other));
	other.device = 0x881C;
	CHECK(!hal_cfi_sgold_die(&other));
	other.base = 0xA2000000u;
	other.size /= 2;
	CHECK(!hal_cfi_sgold_die(&other));
	test_volumes(&c);
	test_apps(&c);
	test_crash_log(&c);
	CHECK(!amd_bad);
	puts(failures ? "FAIL" : "PASS");
	return failures != 0;
}
