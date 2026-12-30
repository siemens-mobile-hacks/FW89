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
/* Status bits besides SR7 that the chip reports, and the last commands written. */
static uint16_t sr_extra;
static uint16_t cmds[8];
static unsigned ncmds;

uint32_t cfi_irq_mask(void) {
	return 0;
}

void cfi_irq_restore(uint32_t state) {
	(void)state;
}

bool cfi_irq_waiting(uint32_t state, unsigned min_priority) {
	(void)state;
	(void)min_priority;
	return false;
}

uint32_t cfi_time_us(void) {
	return 0;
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
	return ready ? HAL_CFI_SR_READY | sr_extra : 0;
}

void hal_cfi_put(uint32_t addr, uint16_t value) {
	assert(addr == BASE + 0x260000);
	stores++;
	if (ncmds < 8)
		cmds[ncmds++] = value;
	if (value == 0xff)
		read_array++;
}

/* FW89's disks (D116): layout A's (138 sectors) and layout B's. */
static const uint32_t disk_a[][2] = {
        {BASE + 0x20000, BASE + 0x80000}, {BASE + 0xa0000, BASE + 0x200000},
        {BASE + 0x260000, BASE + 0x800000}, {BASE + 0xe00000, BASE + 0xfe0000},
        {BASE + 0x1800000, BASE + 0x2000000}};
static const uint32_t disk_b[][2] = {{BASE + 0x40000, BASE + 0x80000}, {BASE + 0x1200000, BASE + 0x1fa0000}};

/* Describe layout A's protected sectors independently of the driver's allowlist. */
static bool protected_a(uint32_t off) {
	return off == 0 || off == 0x80000 || off == 0x200000 || off == 0x220000 || off == 0x240000 ||
	       (off >= 0x800000 && off < 0xe00000) || off == 0xfe0000;
}

static void check_map(bool disk) {
	unsigned count = 0;
	for (uint32_t off = 0; off < 0x2000000; off += BLOCK) {
		bool stock = (off >= 0x260000 && off < 0x800000) || off >= 0x1800000;
		bool allowed = stock;
		if (disk)
			allowed = !protected_a(off) && (off < 0x1000000 || off >= 0x1800000);
		assert(hal_cfi_writable(BASE + off, BLOCK) == allowed);
		for (unsigned i = 0; i < BLOCK; i += 2)
			assert(hal_cfi_writable(BASE + off + i, 2) == allowed);
		if (!allowed && off)
			assert(!hal_cfi_writable(BASE + off - 2, 4));
		if (allowed)
			count++;
	}
	assert(count == (disk ? 138 : 109));
	assert(!hal_cfi_writable(BASE + 0x260000, 0));
	assert(!hal_cfi_writable(BASE + 0x260000, UINT32_MAX));
	assert(!hal_cfi_writable(BASE + 0x1fffffe, 4));
	assert(!hal_cfi_writable(UINT32_MAX, 2));
	/* The apps area (D114): one run, the S66's old audio sectors in it. */
	assert(hal_cfi_apps_open(BASE + 0x1000000, BLOCK) == 0);
	assert(hal_cfi_apps_open(BASE + 0x1180000, BLOCK) == 0);
	assert(hal_cfi_writable(BASE + 0x1180000, BLOCK));
	assert(hal_cfi_apps_open(BASE + 0x17e0000, BLOCK) == 0);
	assert(hal_cfi_apps_open(BASE + 0xfe0000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(BASE + 0x220000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(BASE + 0x820000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(0, 0) == 0);
}

/* A layout B map whose runs (wrongly) reach into every kept region: only the volumes' own
 * sectors outside BCORE, EELITE, EXIT, EEFULL, the table and FW89's windows are writable; with FW89's
 * disk, its runs too; the apps area's second run starts at 220000, A's EEFULL. */
static void check_layout_b(void) {
	static const uint32_t runs[][2] = {
	        {BASE, BASE + 0x80000}, {BASE + 0x1200000, BASE + 0x2000000}, {BASE + 0x2020000, BASE + 0x4000000}};
	hal_cfi_sgold_volumes(runs, 3);
	unsigned count = 0;
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK) {
		bool allowed = (off >= 0x40000 && off < 0x80000) || (off >= 0x1200000 && off < 0x1fa0000) ||
		               off >= 0x2020000;
		assert(hal_cfi_writable(BASE + off, BLOCK) == allowed);
		count += allowed;
	}
	assert(count == 2 + 109 + 255);
	assert(!hal_cfi_writable(BASE + 0x1f80000, 0x40000));
	assert(!hal_cfi_writable(BASE + 0x2000000, 0x40000));
	hal_cfi_sgold_disk(disk_b, 2);
	count = 0;
	for (uint32_t off = 0; off < 0x2000000; off += BLOCK) {
		bool allowed = (off >= 0x40000 && off < 0x80000) || (off >= 0x1200000 && off < 0x1fa0000);
		assert(hal_cfi_writable(BASE + off, BLOCK) == allowed);
		count += allowed;
	}
	assert(count == 111);
	/* A disk that leaves the apps area part of its run and of the stock's volumes (D154). */
	static const uint32_t smaller[][2] = {{BASE + 0x40000, BASE + 0x80000}, {BASE + 0x1600000, BASE + 0x1fa0000}};
	hal_cfi_sgold_disk(smaller, 2);
	assert(!hal_cfi_writable(BASE + 0x1200000, BLOCK) && hal_cfi_writable(BASE + 0x1600000, BLOCK));
	assert(hal_cfi_apps_open(BASE + 0x15e0000, BLOCK) == 0 && hal_cfi_writable(BASE + 0x15e0000, BLOCK));
	assert(hal_cfi_apps_open(BASE + 0x1600000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(0, 0) == 0 && !hal_cfi_writable(BASE + 0x15e0000, BLOCK));
	hal_cfi_sgold_disk(NULL, 0);
	assert(hal_cfi_apps_open(BASE + 0xa0000, BLOCK) == 0);
	assert(hal_cfi_apps_open(BASE + 0x220000, BLOCK) == 0);
	assert(hal_cfi_writable(BASE + 0x220000, BLOCK));
	assert(hal_cfi_apps_open(BASE + 0x200000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(BASE + 0x20000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(BASE + 0x7e0000, BLOCK) == 0);
	assert(hal_cfi_apps_open(BASE + 0x800000, BLOCK) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_apps_open(0, 0) == 0);
}

#ifdef FW89_RAMBOOT
/* Over the cable: nothing before the storage has found the phone's layout, then its stock's volumes
 * alone, on either layout; no disk of FW89's, no apps area. */
static void check_ram_boot(void) {
	static const uint32_t runs[][2] = {{BASE, BASE + 0x80000}, {BASE + 0x1400000, BASE + 0x2000000}};
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK)
		assert(!hal_cfi_writable(BASE + off, BLOCK));
	hal_cfi_sgold_volumes(runs, 2);
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK)
		assert(hal_cfi_writable(BASE + off, BLOCK) ==
		        ((off >= 0x40000 && off < 0x80000) || (off >= 0x1400000 && off < 0x1fa0000)));
	hal_cfi_sgold_volumes(NULL, 0);
	hal_cfi_sgold_layout_a(true);
	hal_cfi_sgold_disk(disk_a, 5);
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK)
		assert(hal_cfi_writable(BASE + off, BLOCK) ==
		        ((off >= 0x260000 && off < 0x800000) || (off >= 0x1800000 && off < 0x2000000)));
	assert(hal_cfi_apps_open(BASE + 0x1000000, BLOCK) == HAL_CFI_ERR_REFUSED);
	hal_cfi_sgold_layout_a(false);
	assert(!hal_cfi_writable(BASE + 0x260000, BLOCK));
}
#endif

int main(void) {
#ifdef FW89_RAMBOOT
	check_ram_boot();
	puts("PASS SGOLD NOR guard of a RAM boot");
	return 0;
#endif
	const struct hal_cfi_chip chip = {
	        .base = BASE, .size = 0x2000000, .cmdset = HAL_CFI_CMDSET_INTEL_EXT,
	        .buffer_size = 64, .nregions = 2, .region = {{0, 255, BLOCK}, {0x1fe0000, 4, 0x8000}}
	};
	for (uint32_t off = 0; off < 0x4000000; off += BLOCK)
		assert(!hal_cfi_writable(BASE + off, BLOCK));
	hal_cfi_sgold_disk(disk_a, 5);
	for (uint32_t off = 0; off < 0x2000000; off += BLOCK)
		assert(!hal_cfi_writable(BASE + off, BLOCK));
	hal_cfi_sgold_disk(NULL, 0);
	check_layout_b();
	hal_cfi_sgold_volumes(NULL, 0);
	hal_cfi_sgold_layout_a(true);
	check_map(false);
	hal_cfi_sgold_disk(disk_a, 5);
	check_map(true);
	static const uint32_t smaller[][2] = {{BASE + 0x1a00000, BASE + 0x2000000}};
	hal_cfi_sgold_disk(smaller, 1);
	assert(!hal_cfi_writable(BASE + 0x1800000, BLOCK) && !hal_cfi_writable(BASE + 0x260000, BLOCK));
	assert(hal_cfi_writable(BASE + 0x1a00000, BLOCK));
	assert(hal_cfi_apps_open(BASE + 0x1800000, BLOCK) == 0);
	assert(hal_cfi_apps_open(0, 0) == 0);
	hal_cfi_sgold_disk(NULL, 0);
	check_map(false);
	assert(hal_cfi_erase(&chip, BASE + 0x20000) == HAL_CFI_ERR_REFUSED);
	assert(hal_cfi_lock(&chip, BASE + 0x220000) == HAL_CFI_ERR_REFUSED);
	assert(!stores);
	assert(hal_cfi_erase(&chip, BASE + 0x260000) == HAL_CFI_ERR_TIMEOUT);
	assert(hal_cfi_busy() && !read_array);
	assert(hal_cfi_poll(&chip, BASE + 0x260000) == HAL_CFI_ERR_TIMEOUT);
	assert(hal_cfi_busy() && !read_array);
	ready = true;
	assert(!hal_cfi_poll(&chip, BASE + 0x260000));
	assert(!hal_cfi_busy() && read_array == 1);
	/* The blank check (doc/hw/nor-flash.md fact 38): the performance command set's only. */
	unsigned before = stores;
	assert(hal_cfi_blank_check(&chip, BASE + 0x260000) == HAL_CFI_ERR_PARAM && stores == before);
	struct hal_cfi_chip perf = chip;
	perf.cmdset = HAL_CFI_CMDSET_INTEL_PERF;
	assert(hal_cfi_blank_check(&perf, BASE + 0x20000) == HAL_CFI_ERR_REFUSED && stores == before);
	ncmds = 0;
	unsigned arrays = read_array;
	assert(hal_cfi_blank_check(&perf, BASE + 0x260000) == 1);
	assert(ncmds == 4 && cmds[0] == 0x50 && cmds[1] == 0xBC && cmds[2] == 0xD0 && cmds[3] == 0xFF);
	assert(read_array == arrays + 1 && !hal_cfi_busy());
	sr_extra = HAL_CFI_SR_ERASE_ERR;
	ncmds = 0;
	assert(hal_cfi_blank_check(&perf, BASE + 0x260000) == 0);
	assert(ncmds == 5 && cmds[3] == 0x50 && cmds[4] == 0xFF && !hal_cfi_busy());
	sr_extra = HAL_CFI_SR_VPP_ERR;
	assert(hal_cfi_blank_check(&perf, BASE + 0x260000) == HAL_CFI_ERR_VPP);
	sr_extra = 0;
	puts("PASS SGOLD stock and disk NOR guards (A new and old, B), apps area, protected ranges, timeout, blank check");
	return 0;
}
