// SPDX-License-Identifier: MIT
/*
 * hal/src/cfi with platform/flashmap against the model of the EL71's flash (intel_chip.h): an
 * operation that outlasts its time limit leaves the flash alone until it has ended.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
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

uint32_t hal_stm_us(void) {
	return (uint32_t)(intel_now += 7);
}

uint64_t hal_time_us(void) {
	return intel_now;
}

void hal_msleep(uint32_t ms) {
	intel_now += ms * 1000;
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

int main(void) {
	test_basic();
	test_timeouts();
	if (failures)
		return 1;
	puts("PASS Intel/ST driver: basics, time-outs");
	return 0;
}
