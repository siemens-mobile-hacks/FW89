/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include "cfi-internal.h"

#define BASE 0xa0000000u
#define BLOCK 0x20000u

static bool ready;
static uint32_t ticks;
static unsigned read_array, stores;

uint32_t cfi_irq_mask(void) {
	return 0;
}

void cfi_irq_restore(uint32_t state) {
	(void)state;
}

void cfi_set_amd(uint32_t addr) {
	(void)addr;
	assert(false);
}

uint32_t hal_stm_us(void) {
	ticks += 50000;
	return ticks;
}

void hal_msleep(uint32_t ms) {
	ticks += ms * 1000;
}

uint16_t cfi_get(uint32_t addr) {
	assert(addr == BASE + 0x260000);
	return ready ? HAL_CFI_SR_READY : 0;
}

void hal_cfi_put(uint32_t addr, uint16_t value) {
	assert(addr == BASE + 0x260000);
	stores++;
	if (value == 0xff)
		read_array++;
}

/* Describe protected sectors independently of the driver's allowlist. */
static bool protected(uint32_t off) {
	return off == 0 || off == 0x80000 || off == 0x220000 || off == 0x240000 ||
	       (off >= 0x800000 && off < 0xe00000) || off == 0xfe0000 ||
	       off == 0x1180000 || off == 0x11a0000;
}

static void check_map(bool pooled) {
	unsigned count = 0;
	for (uint32_t off = 0; off < 0x2000000; off += BLOCK) {
		bool stock = (off >= 0x260000 && off < 0x800000) || off >= 0x1800000;
		bool allowed = pooled ? !protected(off) : stock;
		assert(hal_cfi_writable(BASE + off, BLOCK) == allowed);
		for (unsigned i = 0; i < BLOCK; i += 2)
			assert(hal_cfi_writable(BASE + off + i, 2) == allowed);
		if (!allowed && off)
			assert(!hal_cfi_writable(BASE + off - 2, 4));
		if (allowed)
			count++;
	}
	assert(count == (pooled ? 201 : 109));
	assert(!hal_cfi_writable(BASE + 0x260000, 0));
	assert(!hal_cfi_writable(BASE + 0x260000, UINT32_MAX));
	assert(!hal_cfi_writable(BASE + 0x1fffffe, 4));
	assert(!hal_cfi_writable(UINT32_MAX, 2));
}

/* A layout B map whose runs (wrongly) reach into every kept region: only the volumes' own
 * sectors outside BCORE, EELITE, EEFULL and FW89's windows are writable. */
static void check_layout_b(void) {
	static const uint32_t runs[][2] = {
	        {BASE, BASE + 0x80000}, {BASE + 0x1200000, BASE + 0x2000000}, {BASE + 0x2020000, BASE + 0x4000000}};
	hal_cfi_sgold_volumes(runs, 3);
	unsigned count = 0;
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK) {
		bool allowed = (off >= 0x40000 && off < 0x80000) || (off >= 0x1200000 && off < 0x1fc0000) ||
		               off >= 0x2020000;
		assert(hal_cfi_writable(BASE + off, BLOCK) == allowed);
		count += allowed;
	}
	assert(count == 2 + 110 + 255);
	assert(!hal_cfi_writable(BASE + 0x1fa0000, 0x40000));
	assert(!hal_cfi_writable(BASE + 0x2000000, 0x40000));
}

int main(void) {
	const struct hal_cfi_chip chip = {
	        .base = BASE, .size = 0x2000000, .cmdset = HAL_CFI_CMDSET_INTEL_EXT,
	        .buffer_size = 64, .nregions = 2, .region = {{0, 255, BLOCK}, {0x1fe0000, 4, 0x8000}}
	};
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK)
		assert(!hal_cfi_writable(BASE + off, BLOCK));
	hal_cfi_s66_pool(true);
	for (uint32_t off = 0; off < 0x2000000; off += BLOCK)
		assert(!hal_cfi_writable(BASE + off, BLOCK));
	hal_cfi_s66_pool(false);
	check_layout_b();
	hal_cfi_sgold_volumes(NULL, 0);
	hal_cfi_sgold_layout_a(true);
	check_map(false);
	hal_cfi_s66_pool(true);
	check_map(true);
	hal_cfi_s66_pool(false);
	check_map(false);
	assert(hal_cfi_erase(&chip, BASE + 0x20000) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_lock(&chip, BASE + 0x220000) == HAL_CFI_ERR_REFUSED);
	assert(!stores);
	assert(hal_cfi_erase(&chip, BASE + 0x260000) == HAL_CFI_ERR_TIMEOUT);
	assert(hal_cfi_busy() && !read_array);
	assert(hal_cfi_poll(&chip, BASE + 0x260000) == 1);
	assert(hal_cfi_busy() && !read_array);
	ready = true;
	assert(!hal_cfi_poll(&chip, BASE + 0x260000));
	assert(!hal_cfi_busy() && read_array == 1);
	puts("PASS S66 stock and pooled NOR guards, layout B volumes, protected ranges and timeout");
	return 0;
}
