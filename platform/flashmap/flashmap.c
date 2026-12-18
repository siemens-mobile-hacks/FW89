/* SPDX-License-Identifier: MIT */
/* The run-time flash map and the data region's program and erase (platform/flashmap.h). */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <platform/flashmap.h>

#define MAX_CHIPS 2

/* Where the CPU sees flash; the host tests map it to a RAM copy. */
#ifndef FLASHMAP_PTR
#define FLASHMAP_PTR(addr) ((const void *)(uintptr_t)(addr))
#endif

static struct hal_cfi_chip g_chips[MAX_CHIPS];
static unsigned g_nchips;
static struct flashmap_data g_data;
static uint32_t g_ops;
static uint64_t g_busy_us;
static uint32_t g_lo, g_hi;

void flashmap_get_stats(struct flashmap_stats *stats) {
	stats->ops = g_ops;
	stats->busy_us = g_busy_us;
	stats->lo = g_lo;
	stats->hi = g_hi;
	stats->now_us = hal_time_us();
}

void flashmap_reset_stats(void) {
	g_ops = 0;
	g_busy_us = 0;
	g_lo = g_hi = 0;
}

void flashmap_set_min_busy(uint32_t us) {
	hal_cfi_set_min_busy(us);
}

static const struct fw89_board_region *region_at(uint32_t addr) {
	for (unsigned i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (addr >= r->start && addr - r->start < r->size)
			return r;
	}
	return NULL;
}

const char *flashmap_region_name(uint32_t addr) {
	const struct fw89_board_region *r = region_at(addr);

	return r ? r->name : NULL;
}

void flashmap_check(uint32_t addr, uint32_t len) {
	if (len == 0 || !hal_cfi_writable(addr, len)) {
		const char *name = flashmap_region_name(addr);
		hal_panic("flashmap: write to %s at 0x%08lx+0x%lx refused", name ? name : "unmapped",
		        (unsigned long)addr, (unsigned long)len);
	}
}

static const struct hal_cfi_chip *chip_at(uint32_t addr) {
	for (unsigned i = 0; i < g_nchips; i++) {
		if (addr >= g_chips[i].base && addr - g_chips[i].base < g_chips[i].size)
			return &g_chips[i];
	}
	return NULL;
}

const struct hal_cfi_chip *flashmap_chip(uint32_t addr) {
	return chip_at(addr);
}

/* The code FW89 runs from the flash (the fw region up to the end of the last apps region): no
 * data block may share a read-while-write partition with it, or a program would take the code
 * out of read-array mode (a die without partitions, doc/hw/flash-chips.md). */
static bool shares_code(const struct hal_cfi_chip *c, uint32_t addr) {
#if defined(FW89_FLASH_FW_START) && defined(FW89_FLASH_APPS_SPANS)
	static const uint32_t apps[FW89_FLASH_APPS_COUNT][2] = FW89_FLASH_APPS_SPANS;
	uint32_t start, size;
	const uint32_t code = FW89_FLASH_FW_START;
	const uint32_t code_end = apps[FW89_FLASH_APPS_COUNT - 1][0] + apps[FW89_FLASH_APPS_COUNT - 1][1];

	if (hal_cfi_partition(c, addr, &start, &size))
		return true;
	return start < code_end && start + size > code;
#else
	(void)c;
	(void)addr;
	return false;
#endif
}

int flashmap_init(void) {
	const struct fw89_board_region *data = region_at(fw89_board()->data_start);
	uint32_t addr = fw89_board()->data_start, end = fw89_board()->data_start + fw89_board()->data_size;
	uint32_t buffer = UINT32_MAX;

	if (!data || data->start != fw89_board()->data_start || data->size != fw89_board()->data_size)
		return HAL_CFI_ERR_PARAM;
	g_nchips = 0;
	while (addr < end) {
		if (g_nchips == MAX_CHIPS)
			return HAL_CFI_ERR_NOCHIP;
		struct hal_cfi_chip *c = &g_chips[g_nchips];
		int err = hal_cfi_probe(addr & ~0xFFFFu, c);
		if (err)
			return err;
		g_nchips++;
		if (c->buffer_size < buffer)
			buffer = c->buffer_size;
		addr = c->base + c->size;
	}

	/* Every data block must be made of whole erase blocks of one chip. */
	for (addr = fw89_board()->data_start; addr < end; addr += fw89_board()->flash_block) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t a = addr, start, size;
		if (!c || c != chip_at(addr + fw89_board()->flash_block - 1))
			return HAL_CFI_ERR_PARAM;
		while (a < addr + fw89_board()->flash_block) {
			if (hal_cfi_block(c, a, &start, &size) || start != a)
				return HAL_CFI_ERR_PARAM;
			a += size;
		}
		if (a != addr + fw89_board()->flash_block || shares_code(c, addr))
			return HAL_CFI_ERR_PARAM;
	}

	g_data = (struct flashmap_data){
	        .start = fw89_board()->data_start,
	        .size = fw89_board()->data_size,
	        .block = fw89_board()->flash_block,
	        .blocks = fw89_board()->data_size / fw89_board()->flash_block,
	        .buffer = buffer,
	};
	return 0;
}

int flashmap_init_readonly(void) {
	g_nchips = 0;
	g_data = (struct flashmap_data){
	        .start = fw89_board()->data_start,
	        .size = fw89_board()->data_size,
	        .block = fw89_board()->flash_block,
	        .blocks = fw89_board()->data_size / fw89_board()->flash_block,
	        .buffer = 0,
	};
	return 0;
}

/* What FW89 reads of the flash outside /data while it runs: the battery calibration in EELITE,
 * the DSP stream and the MIDI bank in fw and stock (doc/ramboot.md, "Writing the FFS"). */
static bool read_at_run_time(const struct fw89_board_region *r) {
	return !strcmp(r->name, "EELITE") || !strcmp(r->name, "fw") || !strcmp(r->name, "stock");
}

const char *flashmap_shares_partition(uint32_t addr, uint32_t len) {
	for (uint32_t a = addr; a - addr < len;) {
		const struct hal_cfi_chip *c = chip_at(a);
		uint32_t start, size;
		if (!c || hal_cfi_partition(c, a, &start, &size))
			return "unprobed flash";
		for (unsigned i = 0; i < fw89_board()->region_count; i++) {
			const struct fw89_board_region *r = &fw89_board()->regions[i];
			if (read_at_run_time(r) && r->start < start + size && start < r->start + r->size)
				return r->name;
		}
		a = start + size;
	}
	return NULL;
}

static unsigned protection(uint32_t addr, uint32_t len, unsigned *cleared) {
	unsigned n = 0;

	for (uint32_t a = addr; a - addr < len;) {
		const struct hal_cfi_chip *c = chip_at(a);
		uint32_t start, size;
		if (!c || hal_cfi_block(c, a, &start, &size))
			return n + 1;
		if (c->cmdset == HAL_CFI_CMDSET_AMD) {
			int state = hal_cfi_lock_state(c, start);
			if (state == 1 && cleared && start == a && size <= len - (a - addr) &&
			        hal_cfi_clear_stock_dyb(c, start) == 0)
				(*cleared)++;
			else if (state != 0)
				n++;
		}
		a = start + size;
	}
	return n;
}

unsigned flashmap_protected(uint32_t addr, uint32_t len) {
	return protection(addr, len, NULL);
}

unsigned flashmap_prepare_stock(uint32_t addr, uint32_t len, unsigned *cleared) {
	*cleared = 0;
	return protection(addr, len, cleared);
}

_Static_assert(FLASHMAP_ERR_REFUSED == HAL_CFI_ERR_REFUSED, "flashmap.h's copy");

static unsigned refusal(struct flashmap_refusal *out, unsigned n, unsigned max, uint32_t addr,
        uint32_t len) {
	static const uint16_t ones[2] = {0xFFFF, 0xFFFF};
	const struct hal_cfi_chip *c = chip_at(addr);

	if (n == max || !c || len > sizeof(ones) || hal_cfi_writable(addr, len))
		return n;
	out[n] = (struct flashmap_refusal){addr, len, hal_cfi_program(c, addr, ones, len)};
	return n + 1;
}

unsigned flashmap_refusals(struct flashmap_refusal *out, unsigned max) {
	unsigned n = 0;

	for (unsigned i = 0; i < fw89_board()->region_count; i++)
		n = refusal(out, n, max, fw89_board()->regions[i].start, 2);
#ifdef FW89_RAMBOOT
	for (unsigned i = 0; i < fw89_board()->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &fw89_board()->stock_ffs[i];
		n = refusal(out, n, max, v->start - 2, 2);
		n = refusal(out, n, max, v->start - 2, 4);
		n = refusal(out, n, max, v->start + v->size - 2, 4);
		n = refusal(out, n, max, v->start + v->size, 2);
	}
#endif
	return n;
}

const struct flashmap_data *flashmap_data(void) {
	return &g_data;
}

int flashmap_read(uint32_t off, void *buf, size_t len) {
	if (off > g_data.size || len > g_data.size - off)
		return HAL_CFI_ERR_PARAM;
	memcpy(buf, FLASHMAP_PTR(g_data.start + off), len);
	return 0;
}

/* ELKA puts the 16-byte header in the last 32-byte unit. SGOLD2 puts it
 * first. FFS_0 alone cannot distinguish stock Data from FW89's whole disk.
 * Require all three stock runs, or a single label across the whole region. */
enum flashmap_layout flashmap_identify(void) {
	const struct fw89_board *b = fw89_board();
	bool stock = b->stock_ffs_count == 3;
	unsigned single = 0, legacy = 0;
	uint32_t header = fw89_board_is(FW89_PHONE_S75) ? 0 : g_data.block - 32;
	if (!g_data.blocks)
		return FLASHMAP_UNKNOWN;
	for (uint32_t i = 0; i < g_data.blocks; i++) {
		uint32_t addr = g_data.start + i * g_data.block;
		const uint8_t *h = FLASHMAP_PTR(addr + header);
		bool valid = !memcmp(h + 12, "\xf0\xff\xff\xff", 4);
		bool reclaim = !memcmp(h + 12, "\xc0\xff\xff\xff", 4);
		if (valid || reclaim) {
			single += !memcmp(h, "FFS_0\0\0", 8);
			legacy += !memcmp(h, "FFS\0\0\0\0", 8);
		}
		for (unsigned j = 0; stock && j < b->stock_ffs_count; j++) {
			const struct fw89_board_stock_ffs *v = &b->stock_ffs[j];
			if (addr < v->start || addr - v->start >= v->size)
				continue;
			char name[8] = {0};
			memcpy(name, v->name, strlen(v->name));
			stock = valid && !memcmp(h, name, 8);
		}
	}
	if (stock)
		return FLASHMAP_STOCK;
	if (single == g_data.blocks)
		return FLASHMAP_SINGLE;
	if (legacy == g_data.blocks)
		return FLASHMAP_LEGACY_FFS;
	/* The absence of a valid block header does not imply blank NOR. */
	const uint32_t *words = FLASHMAP_PTR(g_data.start);
	for (uint32_t i = 0; i < g_data.size / sizeof(*words); i++)
		if (words[i] != UINT32_MAX)
			return FLASHMAP_UNKNOWN;
	return FLASHMAP_ERASED;
}

/* Runs op on [addr, addr + len) one erase block at a time, unlocking each block for it. */
static int each_block(uint32_t addr, uint32_t len, const uint8_t *src, bool erase) {
	flashmap_check(addr, len);
	while (len) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t start, size;
		if (!c || hal_cfi_block(c, addr, &start, &size))
			return HAL_CFI_ERR_PARAM;
		uint32_t n = start + size - addr;
		if (n > len)
			n = len;
		flashmap_check(start, size);
		int err = hal_cfi_unlock(c, start);
		uint64_t t0 = hal_time_us();
		if (!err)
			err = erase ? hal_cfi_erase(c, start) : hal_cfi_program(c, addr, src, n);
		g_busy_us += hal_time_us() - t0;
		g_ops++;
		if (!g_lo || addr < g_lo)
			g_lo = addr;
		if (addr + n - 1 > g_hi)
			g_hi = addr + n - 1;
		int lerr = hal_cfi_lock(c, start);
		if (err)
			return err;
		if (lerr)
			return lerr;
		addr += n;
		len -= n;
		if (src)
			src += n;
	}
	return 0;
}

int flashmap_program(uint32_t off, const void *src, size_t len) {
	if (len == 0)
		return 0;
	if ((off & 1) || (len & 1) || off > g_data.size || len > g_data.size - off ||
	        off / g_data.block != (off + len - 1) / g_data.block)
		return HAL_CFI_ERR_PARAM;
	return each_block(g_data.start + off, (uint32_t)len, src, false);
}

int flashmap_erase(uint32_t off) {
	if (off % g_data.block || off >= g_data.size)
		return HAL_CFI_ERR_PARAM;
	return each_block(g_data.start + off, g_data.block, NULL, true);
}
