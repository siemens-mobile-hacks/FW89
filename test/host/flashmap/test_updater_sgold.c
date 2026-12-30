/* SPDX-License-Identifier: MIT */
/* What an update may write on each SGOLD flash layout: updater_sgold_runs from the board data and
 * the NOR driver's own list (hal_cfi_sgold_update) agree sector by sector, both with the layouts of
 * doc/hw/sgold-flash.md; and where a file of a volume in several parts lies. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/updater_runs.h>

#include "cfi-internal.h"

#define BASE   0xA0000000u
#define SECTOR 0x20000u
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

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
	return 0;
}

void hal_msleep(uint32_t ms) {
	(void)ms;
}

uint16_t cfi_get(uint32_t addr) {
	(void)addr;
	assert(!"no access to the chip");
	return 0;
}

void hal_cfi_put(uint32_t addr, uint16_t value) {
	(void)addr;
	(void)value;
	assert(!"no access to the chip");
}

struct layout {
	const char *name;
	uint32_t may[3][2];
	/* BCORE, EELITE, EEFULL, the stock's EXIT, table and descriptors, the FFS. */
	uint32_t never[11][2];
};

static const struct layout layouts[] = {
        {"a", {{0x80000, 0xA0000}, {0x840000, 0xE00000}, {0x1000000, 0x1800000}},
                {{0, 0x20000}, {0xFE0000, 0x1000000}, {0x220000, 0x260000}, {0x200000, 0x220000},
                        {0x820000, 0x840000}, {0x260000, 0x800000},
                        {0x1800000, 0x2000000}}},
        {"b", {{0x80000, 0x200000}, {0x220000, 0x800000}, {0x840000, 0x1200000}},
                {{0, 0x20000}, {0x20000, 0x40000}, {0x1FC0000, 0x2000000}, {0x1FA0000, 0x1FC0000},
                        {0x200000, 0x220000}, {0x800000, 0x840000},
                        {0x1200000, 0x1FA0000}}},
};

static bool in(const uint32_t (*r)[2], unsigned n, uint32_t off) {
	for (unsigned i = 0; i < n; i++)
		if (off >= r[i][0] && off < r[i][1])
			return true;
	return false;
}

static void check_map(const struct fw89_sgold_map *map) {
	const struct layout *l = &layouts[strcmp(map->name, "a") != 0];
	uint32_t runs[UPDATER_SGOLD_RUNS][2];
	unsigned n = updater_sgold_runs(map, runs);

	assert(n <= UPDATER_SGOLD_RUNS);
	hal_cfi_sgold_update(l == &layouts[0]);
	for (uint32_t off = 0; off < 0x4000000; off += SECTOR) {
		bool may = in(l->may, COUNT(l->may), off);
		uint32_t at = BASE + off;
		assert(!may || !in(l->never, COUNT(l->never), off));
		assert(updater_in_runs(runs, n, at, SECTOR) == may);
		assert(hal_cfi_apps_open(at, SECTOR) == (may ? 0 : HAL_CFI_ERR_REFUSED));
		assert(hal_cfi_writable(at, SECTOR) == may);
		/* Only the open block, and nothing beside it. */
		assert(!hal_cfi_writable(at + SECTOR, 2) && !hal_cfi_writable(at + SECTOR - 2, 4));
		assert(hal_cfi_apps_open(0, 0) == 0 && !hal_cfi_writable(at, 2));
	}
	assert(!updater_in_runs(runs, n, UPDATER_SGOLD_BODY, 0));
	assert(!updater_in_runs(runs, n, UPDATER_SGOLD_BODY, UINT32_MAX));
	/* On layouts B the apps area goes on where FW89's body may end. */
	assert(updater_in_runs(runs, n, UPDATER_SGOLD_BODY_END - 2, 4) == (l != &layouts[0]));

	/* The same as upd89_check sees it: [fw_start, end) without the kept ranges and the gap. */
	struct updater_phone phone;
	updater_sgold_phone(map, &phone);
	assert(!strcmp(phone.image, UPDATER_SGOLD_IMAGE) && !strcmp(phone.layout, map->name));
	for (uint32_t off = 0; off < 0x4000000; off += SECTOR) {
		uint32_t at = BASE + off;
		bool may = at >= phone.fw_start && at < phone.end;
		for (unsigned i = 0; i < phone.nkept; i++)
			may = may && !(at >= phone.kept[i][0] && at - phone.kept[i][0] < phone.kept[i][1]);
		assert(may == in(l->may, COUNT(l->may), off));
	}
}

static void check_places(void) {
	static const uint32_t parts[][2] = {{0x1000, 0x3000}, {0x9000, 0xA000}, {0x5000, 0x8000}};
	struct updater_run run[4] = {{0, 0x800}, {0x1800, 0x2000}, {0x3000, 0x3000}};
	uint32_t n = 3;

	assert(updater_place_runs(run, &n, 4, parts, 3) == false); /* 1800 needs three pieces: five */
	memcpy(run, (struct updater_run[]){{0, 0x800}, {0x1800, 0x1000}, {0x3000, 0x3000}},
	        3 * sizeof(run[0]));
	n = 3;
	assert(updater_place_runs(run, &n, 4, parts, 3) && n == 4);
	assert(run[0].at == 0x1000 && run[0].len == 0x800);
	assert(run[1].at == 0x2800 && run[1].len == 0x800);
	assert(run[2].at == 0x9000 && run[2].len == 0x800);
	assert(run[3].at == 0x5000 && run[3].len == 0x3000);
	run[0] = (struct updater_run){0x6000, 1}; /* past the volume's end */
	n = 1;
	assert(!updater_place_runs(run, &n, 4, parts, 3));
	run[0] = (struct updater_run){0x5000, 0x2000};
	n = 1;
	assert(!updater_place_runs(run, &n, 4, parts, 3));
}

int main(void) {
	/* Nothing before the updater knows the layout. */
	for (uint32_t off = 0; off < 0x4000000; off += SECTOR)
		assert(hal_cfi_apps_open(BASE + off, SECTOR) == HAL_CFI_ERR_REFUSED &&
		       !hal_cfi_writable(BASE + off, 2));
	for (unsigned i = 0; i < FW89_SGOLD_MAPS; i++)
		check_map(&fw89_sgold_maps[i]);
	check_places();
	puts("PASS SGOLD update ranges");
	return 0;
}
