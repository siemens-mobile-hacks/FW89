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
static hal_mutex_t g_op_lock;
static bool g_op_lock_ready, g_frozen;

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
	if (!g_op_lock_ready) {
		hal_mutex_init(&g_op_lock);
		g_op_lock_ready = true;
	}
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

/* What FW89 reads of the flash outside /data while it runs: the battery calibration in EELITE
 * and its own code and data in fw. */
static bool read_at_run_time(const struct fw89_board_region *r) {
	return !strcmp(r->name, "EELITE") || !strcmp(r->name, "fw");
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
 * Require all three stock runs, or a single label across the whole region.
 *
 * A stock volume's block is the volume's when its header has the volume's label and says valid
 * (F0) or being reclaimed (C0, a reclaim a cut of power stopped, B4). Any of its other blocks may
 * be on their way to the volume: blank, half erased, or a format a cut stopped (every bit of the
 * label set, state neither F0 nor C0). The stock keeps such blocks, and sieffs's mount formats
 * them all as the firmware does (st_scan, st_repair_blocks). A block of another label, or a volume
 * with no block of its label left, is not a stock volume. FW89's own disk (FFS_0 or the legacy
 * FFS across the region) is the same: at least one labelled block, the rest on their way
 * (owner, 2026-12-18: any number of blocks on their way, not one). */
static struct flashmap_verdict g_verdict;

/* Every bit of label set in the header's 8 bytes: blank, or a header a cut stopped on its way. */
static bool on_the_way(const uint8_t *h, const char *label) {
	uint8_t want[8] = {0};
	memcpy(want, label, strlen(label));
	for (unsigned k = 0; k < 8; k++)
		if ((h[k] & want[k]) != want[k])
			return false;
	return true;
}

static void stock_fail(const char *volume, const char *check, uint32_t addr, const uint8_t *h) {
	if (g_verdict.volume)
		return;
	g_verdict.volume = volume;
	g_verdict.check = check;
	g_verdict.addr = addr;
	for (unsigned i = 0; i < 8; i++)
		g_verdict.name[i] = h[i] >= 0x20 && h[i] < 0x7f ? (char)h[i] : h[i] ? '?' : 0;
	g_verdict.name[8] = 0;
	g_verdict.state = (uint32_t)h[12] << 24 | (uint32_t)h[13] << 16 | (uint32_t)h[14] << 8 | h[15];
}

const struct flashmap_verdict *flashmap_identify_verdict(void) {
	return &g_verdict;
}

enum flashmap_layout flashmap_identify(void) {
	const struct fw89_board *b = fw89_board();
	bool stock = b->stock_ffs_count == 3;
	unsigned single = 0, legacy = 0, single_way = 0, legacy_way = 0, single_outside = 0;
	unsigned labelled[3] = {0};
	uint32_t header = fw89_board_is(FW89_PHONE_S75) ? 0 : g_data.block - 32;

	g_verdict = (struct flashmap_verdict){.blocks = g_data.blocks};
	if (!g_data.blocks)
		return FLASHMAP_UNKNOWN;
	if (!stock)
		g_verdict.check = "no stock volumes on this board";
	for (uint32_t i = 0; i < g_data.blocks; i++) {
		uint32_t addr = g_data.start + i * g_data.block;
		const uint8_t *h = FLASHMAP_PTR(addr + header);
		bool valid = !memcmp(h + 12, "\xf0\xff\xff\xff", 4);
		bool reclaim = !memcmp(h + 12, "\xc0\xff\xff\xff", 4);
		if (valid || reclaim) {
			bool ffs0 = !memcmp(h, "FFS_0\0\0", 8);
			single += ffs0;
			/* A stock FFS_0 whose other volumes are blank is not FW89's disk cut short. */
			single_outside += ffs0 && (b->stock_ffs_count != 3 || addr < b->stock_ffs[0].start ||
			                                  addr - b->stock_ffs[0].start >= b->stock_ffs[0].size);
			legacy += !memcmp(h, "FFS\0\0\0\0", 8);
		} else {
			single_way += on_the_way(h, "FFS_0");
			legacy_way += on_the_way(h, "FFS");
		}
		for (unsigned j = 0; b->stock_ffs_count == 3 && j < 3; j++) {
			const struct fw89_board_stock_ffs *v = &b->stock_ffs[j];
			if (addr < v->start || addr - v->start >= v->size)
				continue;
			uint8_t name[8] = {0};
			memcpy(name, v->name, strlen(v->name));
			if (valid || reclaim) {
				if (memcmp(h, name, 8)) {
					stock = false;
					stock_fail(v->name, "another label", addr, h);
				} else {
					labelled[j]++;
				}
				continue;
			}
			if (!on_the_way(h, v->name)) {
				stock = false;
				stock_fail(v->name, "unfinished header of another label", addr, h);
			}
		}
	}
	for (unsigned j = 0; b->stock_ffs_count == 3 && j < 3; j++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[j];
		if (labelled[j] || v->start < g_data.start || v->start - g_data.start >= g_data.size)
			continue;
		stock = false;
		stock_fail(v->name, "no block with its label", v->start, FLASHMAP_PTR(v->start + header));
	}
	g_verdict.single = single;
	g_verdict.legacy = legacy;
	if (stock)
		return FLASHMAP_STOCK;
	/* FW89's own disk: the same blocks on their way to the label. */
	if (single_outside && single + single_way == g_data.blocks)
		return FLASHMAP_SINGLE;
	if (legacy && legacy + legacy_way == g_data.blocks)
		return FLASHMAP_LEGACY_FFS;
	/* The absence of a valid block header does not imply blank NOR. */
	const uint32_t *words = FLASHMAP_PTR(g_data.start);
	for (uint32_t i = 0; i < g_data.size / sizeof(*words); i++)
		if (words[i] != UINT32_MAX) {
			g_verdict.not_blank = g_data.start + i * sizeof(*words);
			return FLASHMAP_UNKNOWN;
		}
	return FLASHMAP_ERASED;
}

bool flashmap_grown_head(uint32_t head) {
	const struct fw89_board *b = fw89_board();
	uint32_t header = fw89_board_is(FW89_PHONE_S75) ? 0 : g_data.block - 32;
	uint32_t first = head / g_data.block;
	unsigned outside = 0;

	if (!g_data.blocks || head % g_data.block || first >= g_data.blocks)
		return false;
	for (uint32_t i = 0; i < g_data.blocks; i++) {
		uint32_t addr = g_data.start + i * g_data.block;
		const uint8_t *h = FLASHMAP_PTR(addr + header);
		bool labelled = !memcmp(h + 12, "\xf0\xff\xff\xff", 4) || !memcmp(h + 12, "\xc0\xff\xff\xff", 4);
		if (i < first) {
			/* The head was the apps area: nothing of a volume may be in it. */
			if (labelled)
				return false;
			continue;
		}
		bool ffs0 = labelled && !memcmp(h, "FFS_0\0\0", 8);
		if (!ffs0 && (labelled || !on_the_way(h, "FFS_0")))
			return false;
		outside += ffs0 && (b->stock_ffs_count != 3 || addr < b->stock_ffs[0].start ||
		                           addr - b->stock_ffs[0].start >= b->stock_ffs[0].size);
	}
	return outside > 0;
}

bool flashmap_block_erased(uint32_t off) {
	const uint32_t *w = FLASHMAP_PTR(g_data.start + off);
	for (uint32_t i = 0; i < g_data.block / sizeof(*w); i++)
		if (w[i] != UINT32_MAX)
			return false;
	return true;
}

/* Runs op on [addr, addr + len) one erase block at a time, unlocking each block for it. */
static int each_block_locked(uint32_t addr, uint32_t len, const uint8_t *src, bool erase) {
	if (g_frozen)
		return HAL_CFI_ERR_REFUSED;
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

static int each_block(uint32_t addr, uint32_t len, const uint8_t *src, bool erase) {
	flashmap_check(addr, len);
	if (!g_op_lock_ready)
		return each_block_locked(addr, len, src, erase);
	hal_mutex_lock(&g_op_lock);
	int err = each_block_locked(addr, len, src, erase);
	hal_mutex_unlock(&g_op_lock);
	return err;
}

bool flashmap_apps_hold(bool on) {
	if (!g_op_lock_ready)
		return false;
	if (on) {
		hal_mutex_lock(&g_op_lock);
		if (!g_frozen)
			return true;
	}
	hal_mutex_unlock(&g_op_lock);
	return !on;
}

int flashmap_freeze(uint32_t timeout_ms) {
	if (!g_op_lock_ready) {
		g_frozen = true;
		return 0;
	}
	uint64_t t0 = hal_time_us();
	if (!hal_mutex_timedlock(&g_op_lock, timeout_ms)) {
		g_frozen = true;
		return -1;
	}
	g_frozen = true;
	hal_mutex_unlock(&g_op_lock);
	return (int)((hal_time_us() - t0) / 1000u);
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

int flashmap_blank_check(uint32_t off) {
	if (off % g_data.block || off >= g_data.size)
		return HAL_CFI_ERR_PARAM;
	uint32_t addr = g_data.start + off, end = addr + g_data.block;
	flashmap_check(addr, g_data.block);
	if (g_op_lock_ready)
		hal_mutex_lock(&g_op_lock);
	int r = g_frozen ? HAL_CFI_ERR_REFUSED : 1;
	while (r == 1 && addr < end) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t start, size;
		if (!c || hal_cfi_block(c, addr, &start, &size))
			r = HAL_CFI_ERR_PARAM;
		else {
			r = hal_cfi_blank_check(c, start);
			addr = start + size;
		}
	}
	if (g_op_lock_ready)
		hal_mutex_unlock(&g_op_lock);
	return r;
}

static void (*g_hold)(bool on);
static uint32_t g_ee_addr[HAL_CFI_EEPROM_RANGES];

void flashmap_set_hold(void (*hold)(bool on)) {
	g_hold = hold;
}

int flashmap_eeprom_hold(bool on) {
	if (on) {
		if (!g_hold || !g_op_lock_ready)
			return HAL_CFI_ERR_REFUSED;
		g_hold(true);
		hal_mutex_lock(&g_op_lock);
		if (g_frozen) {
			hal_mutex_unlock(&g_op_lock);
			g_hold(false);
			return HAL_CFI_ERR_REFUSED;
		}
		return 0;
	}
	hal_mutex_unlock(&g_op_lock);
	g_hold(false);
	return 0;
}

/* The block of a range's first byte: each range is inside one block (an EEFULL record never
 * crosses its partition's 64 KiB blocks, an SG partition is one 128 KiB block: eefull_write.h). */
static int ee_block(unsigned i, bool unlock) {
	const struct hal_cfi_chip *c = chip_at(g_ee_addr[i]);

	if (!c)
		return HAL_CFI_ERR_PARAM;
	return unlock ? hal_cfi_unlock(c, g_ee_addr[i]) : hal_cfi_lock(c, g_ee_addr[i]);
}

static bool in_block(const struct hal_cfi_chip *c, uint32_t addr, uint32_t len) {
	uint32_t start, size;

	return c && !hal_cfi_block(c, addr, &start, &size) && len <= size - (addr - start);
}

int flashmap_eeprom_open(const struct flashmap_range *rg, unsigned n) {
	const struct fw89_board_region *r = n ? region_at(rg[0].addr) : NULL;

	if (!r || strcmp(r->name, "EEFULL") || n > HAL_CFI_EEPROM_RANGES)
		return HAL_CFI_ERR_PARAM;
	for (unsigned i = 0; i < n; i++)
		if (region_at(rg[i].addr) != r || rg[i].len == 0 ||
		        rg[i].len > r->size - (rg[i].addr - r->start) ||
		        !in_block(chip_at(rg[i].addr), rg[i].addr, rg[i].len) || ((rg[i].addr | rg[i].len) & 1))
			return HAL_CFI_ERR_PARAM;
	int err = 0;
	for (unsigned i = 0; i < n; i++) {
		g_ee_addr[i] = rg[i].addr;
		hal_cfi_eeprom_window(i, rg[i].addr, rg[i].len);
	}
	for (unsigned i = 0; i < n && !err; i++)
		err = ee_block(i, true);
	if (err)
		flashmap_eeprom_close();
	return err;
}

int flashmap_eeprom_word(uint32_t addr, uint16_t value) {
	const struct hal_cfi_chip *c = chip_at(addr);

	if (!c)
		return HAL_CFI_ERR_PARAM;
	g_ops++;
	return hal_cfi_program_word(c, addr, value);
}

int flashmap_eeprom_program(uint32_t addr, const void *src, uint32_t len) {
	const struct hal_cfi_chip *c = chip_at(addr);

	if (!c)
		return HAL_CFI_ERR_PARAM;
	g_ops++;
	return hal_cfi_program(c, addr, src, len);
}

int flashmap_eeprom_close(void) {
	int err = 0;

	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++) {
		if (!g_ee_addr[i])
			continue;
		int lerr = ee_block(i, false);
		if (!err)
			err = lerr;
	}
	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++) {
		hal_cfi_eeprom_window(i, 0, 0);
		g_ee_addr[i] = 0;
	}
	return err;
}
