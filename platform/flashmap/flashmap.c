/* SPDX-License-Identifier: MIT */
/* The run-time flash map and the data region's program and erase (platform/flashmap.h). */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/disk_release.h>
#include <platform/flashmap.h>

#define MAX_CHIPS 2

/* An erase that a read suspended goes on REST_US after the last such read, or STOP_US after the
 * suspend at the latest, and runs for RUN_US before another read may suspend it. */
#define REST_US 1000u
#define STOP_US 8000u
#define RUN_US  4000u
/* The bytes read beside an erase in one go, and how often the erase may spoil one. */
#define BESIDE_BYTES 2048u
#define BESIDE_TRIES 4u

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

/*
 * The erase under way, for reads beside it (doc/storage.md, "Reading while a block is erased").
 * Changed with hal_sched_hold(). epoch counts the changes: bytes copied between two looks at the
 * same epoch are good.
 */
static struct {
	enum { ERASE_NONE, ERASE_RUNS, ERASE_SUSPENDED, ERASE_ENDED } state;
	volatile uint32_t epoch;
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

/* The code FW89 runs from the flash (the fw region and the apps area up to CODE_END): no data
 * block may share a read-while-write partition with it, or a program would take the code out of
 * read-array mode (a die without partitions, doc/hw/flash-chips.md). */
static bool shares_code(const struct hal_cfi_chip *c, uint32_t addr, uint32_t code_end) {
#ifdef FW89_FLASH_FW_START
	uint32_t start, size;

	if (hal_cfi_partition(c, addr, &start, &size))
		return true;
	return start < code_end && start + size > FW89_FLASH_FW_START;
#else
	(void)c;
	(void)addr;
	(void)code_end;
	return false;
#endif
}

/* The first word of the block at ADDR that isn't all ones, 0 if none. */
static uint32_t used_word(uint32_t addr) {
	const uint32_t *w = FLASHMAP_PTR(addr);

	for (uint32_t i = 0; i < fw89_board()->flash_block / sizeof(*w); i++)
		if (w[i] != UINT32_MAX)
			return addr + i * sizeof(*w);
	return 0;
}

static uint32_t data_end(void) {
	return fw89_board()->data_start + fw89_board()->data_size;
}

static uint32_t header_offset(void) {
	return fw89_board_is(FW89_PHONE_S75) ? 0 : fw89_board()->flash_block - 32;
}

/* The header of the block at ADDR if it says valid (F0) or being reclaimed (C0), else NULL. */
static const uint8_t *labelled_header(uint32_t addr) {
	const uint8_t *h = FLASHMAP_PTR(addr + header_offset());
	bool valid = !memcmp(h + 12, "\xf0\xff\xff\xff", 4) || !memcmp(h + 12, "\xc0\xff\xff\xff", 4);
	return valid ? h : NULL;
}

#ifndef FW89_RAMBOOT
/* A border (D154): a partition starts there, as the apps area holds code that runs while /data is
 * written, and below it lie whole erase blocks only, which the installer handles one at a time. */
static bool valid_border(uint32_t at) {
	const struct fw89_board *b = fw89_board();
	const struct hal_cfi_chip *c = chip_at(at);
	uint32_t start, size;

	if (!c || at < b->apps_min || at > b->apps_max || hal_cfi_partition(c, at, &start, &size) ||
	        start != at)
		return false;
	for (uint32_t a = b->apps_min; a < at; a += b->flash_block)
		if (!(c = chip_at(a)) || hal_cfi_block(c, a, &start, &size) || start != a ||
		        size != b->flash_block)
			return false;
	return true;
}

/* Whether the partition of ADDR has a block that says it isn't /data's (D155). */
static bool partition_released(uint32_t addr) {
	const struct hal_cfi_chip *c = chip_at(addr);
	uint32_t start, size;

	if (!c || hal_cfi_partition(c, addr, &start, &size))
		return false;
	for (uint32_t a = start; a < start + size; a += fw89_board()->flash_block)
		if (disk_released(FLASHMAP_PTR(a), header_offset()))
			return true;
	return false;
}

/* The highest border up to LIMIT, 0 if none. */
static uint32_t border_below(uint32_t limit) {
	const struct fw89_board *b = fw89_board();

	for (uint32_t at = limit < b->apps_max ? limit : b->apps_max; at >= b->apps_min;
	        at -= b->flash_block)
		if (valid_border(at))
			return at;
	return 0;
}

static uint32_t first_stock_volume(void) {
	const struct fw89_board *b = fw89_board();
	uint32_t first = UINT32_MAX;

	for (unsigned i = 0; i < b->stock_ffs_count; i++)
		if (b->stock_ffs[i].start < first)
			first = b->stock_ffs[i].start;
	return first;
}

static bool stock_volumes(void);

/*
 * Where this phone's apps area ends and its data region starts (D154). Nothing records it but the
 * volumes themselves:
 *  - the stock's three volumes: the apps area takes the unused flash below the lowest one;
 *  - a disk's block labels: the border is below the lowest one, but for those in a partition that a
 *    change of the sizes released (D155);
 *  - no label at all (just erased, or never written): the usual place, or the first border above
 *    it from which on everything is blank, as packages may lie beyond the usual place.
 */
static uint32_t find_border(void) {
	const struct fw89_board *b = fw89_board();
	const uint32_t end = data_end();
	uint32_t lowest = UINT32_MAX, at;

	if (stock_volumes()) {
		at = border_below(first_stock_volume());
		return at ? at : b->data_start;
	}
	for (uint32_t a = b->apps_min; a < end; a += b->flash_block) {
		const uint8_t *h = labelled_header(a);
		if (!h || memcmp(h, "FFS", 3) || (a < b->apps_max && partition_released(a)))
			continue;
		if (a < lowest)
			lowest = a;
		/* Damaged stock volumes: the lowest one's blocks may have lost their labels. */
		if (memcmp(h, "FFS_0\0\0", 8) && memcmp(h, "FFS\0\0\0\0", 8) &&
		        first_stock_volume() < lowest)
			lowest = first_stock_volume();
	}
	if (lowest != UINT32_MAX) {
		at = border_below(lowest);
		return at ? at : b->data_start;
	}
	uint32_t blank = end;
	while (blank > b->data_start && !used_word(blank - b->flash_block))
		blank -= b->flash_block;
	for (at = blank; at <= b->apps_max; at += b->flash_block)
		if (valid_border(at))
			return at;
	return b->data_start;
}
#endif

/* Every data block from START on must be made of whole erase blocks of one chip. */
static bool good_region(uint32_t start) {
	const uint32_t block = fw89_board()->flash_block, end = data_end();

	for (uint32_t addr = start; addr < end; addr += block) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t a = addr, at, size;
		if (!c || c != chip_at(addr + block - 1))
			return false;
		while (a < addr + block) {
			if (hal_cfi_block(c, a, &at, &size) || at != a)
				return false;
			a += size;
		}
		if (a != addr + block || shares_code(c, addr, start))
			return false;
	}
	return true;
}

static void use_region(uint32_t start, uint32_t buffer) {
	g_data = (struct flashmap_data){
	        .start = start,
	        .size = data_end() - start,
	        .block = fw89_board()->flash_block,
	        .blocks = (data_end() - start) / fw89_board()->flash_block,
	        .buffer = buffer,
	};
}

int flashmap_init(void) {
	const struct fw89_board *b = fw89_board();
	const struct fw89_board_region *data = region_at(b->data_start);
	uint32_t start = b->data_start, buffer = UINT32_MAX;

	if (!data || data->start != b->data_start || data->size != b->data_size)
		return HAL_CFI_ERR_PARAM;
	if (!g_op_lock_ready) {
		hal_mutex_init(&g_op_lock);
		g_op_lock_ready = true;
	}
	g_nchips = 0;
	g_suspend_failed = false;
#ifndef FW89_RAMBOOT
	hal_cfi_data_open(0);
	uint32_t addr = b->apps_min;
#else
	uint32_t addr = start;
#endif
	while (addr < data_end()) {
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
#ifndef FW89_RAMBOOT
	start = find_border();
#endif
	if (!good_region(start))
		return HAL_CFI_ERR_PARAM;
#ifndef FW89_RAMBOOT
	int err = hal_cfi_data_open(start);
	if (err)
		return err;
#endif
	use_region(start, buffer);
	return 0;
}

unsigned flashmap_borders(uint32_t *out, unsigned max) {
	unsigned n = 0;
#ifndef FW89_RAMBOOT
	const struct fw89_board *b = fw89_board();
	for (uint32_t at = b->apps_min; g_data.buffer && at <= b->apps_max && n < max; at += b->flash_block)
		if (valid_border(at) && good_region(at))
			out[n++] = at;
#else
	(void)out;
	(void)max;
#endif
	return n;
}

int flashmap_move_border(uint32_t start) {
#ifdef FW89_RAMBOOT
	(void)start;
	return HAL_CFI_ERR_REFUSED;
#else
	if (!g_data.buffer || !valid_border(start) || !good_region(start))
		return HAL_CFI_ERR_PARAM;
	hal_mutex_lock(&g_op_lock);
	int err = g_frozen ? HAL_CFI_ERR_REFUSED : hal_cfi_data_open(start);
	if (!err)
		use_region(start, g_data.buffer);
	hal_mutex_unlock(&g_op_lock);
	return err;
#endif
}

int flashmap_init_readonly(void) {
	g_nchips = 0;
	use_region(fw89_board()->data_start, 0);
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

uint32_t flashmap_unprotected_from(uint32_t lowest, int (*open)(uint32_t block, size_t size),
        void (*close)(uint32_t block, size_t size)) {
	uint32_t at = g_data.start + g_data.size;

	while (at > lowest && at - lowest >= g_data.block) {
		const uint32_t block = at - g_data.block;
		const struct hal_cfi_chip *c = chip_at(block);
		const bool code = block < g_data.start && c && c->cmdset == HAL_CFI_CMDSET_AMD;
		if (code && open(block, g_data.block))
			break;
		const unsigned n = flashmap_protected(block, g_data.block);
		if (code)
			close(block, g_data.block);
		if (n)
			break;
		at = block;
	}
	return at;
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

/* Every bit of label set in the header's 8 bytes: blank, or a header a cut stopped on its way. Or
 * the state 0 and no bit but the label's: an erase that had only cleared cells so far. */
static bool on_the_way(const uint8_t *h, const char *label) {
	uint8_t want[8] = {0};
	bool set = true, cleared = !memcmp(h + 12, "\0\0\0", 4);
	memcpy(want, label, strlen(label));
	for (unsigned k = 0; k < 8; k++) {
		set &= (h[k] & want[k]) == want[k];
		cleared &= !(h[k] & ~want[k]);
	}
	return set || cleared;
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

/* Whether every volume of the stock is there; the first reason why not goes to the verdict. */
static bool stock_volumes(void) {
	const struct fw89_board *b = fw89_board();
	bool stock = b->stock_ffs_count == 3;

	g_verdict = (struct flashmap_verdict){0};
	if (!stock) {
		g_verdict.check = "no stock volumes on this board";
		return false;
	}
	for (unsigned j = 0; j < 3; j++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[j];
		uint8_t name[8] = {0};
		unsigned labelled = 0;
		memcpy(name, v->name, strlen(v->name));
		for (uint32_t addr = v->start; addr - v->start < v->size; addr += b->flash_block) {
			const uint8_t *h = FLASHMAP_PTR(addr + header_offset());
			if (labelled_header(addr)) {
				if (memcmp(h, name, 8)) {
					stock = false;
					stock_fail(v->name, "another label", addr, h);
				} else {
					labelled++;
				}
			} else if (!on_the_way(h, v->name)) {
				stock = false;
				stock_fail(v->name, "unfinished header of another label", addr, h);
			}
		}
		if (!labelled) {
			stock = false;
			stock_fail(v->name, "no block with its label", v->start,
			        FLASHMAP_PTR(v->start + header_offset()));
		}
	}
	return stock;
}

enum flashmap_layout flashmap_identify(void) {
	const struct fw89_board *b = fw89_board();
	unsigned single = 0, legacy = 0, single_way = 0, legacy_way = 0, single_outside = 0;
	bool stock = stock_volumes();

	if (!g_data.blocks)
		return FLASHMAP_UNKNOWN;
	for (uint32_t i = 0; i < g_data.blocks; i++) {
		uint32_t addr = g_data.start + i * g_data.block;
		const uint8_t *h = FLASHMAP_PTR(addr + header_offset());
		if (labelled_header(addr)) {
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
	}
	g_verdict.blocks = g_data.blocks;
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
	for (uint32_t i = 0; i < g_data.blocks; i++)
		if ((g_verdict.not_blank = used_word(g_data.start + i * g_data.block)))
			return FLASHMAP_UNKNOWN;
	return FLASHMAP_ERASED;
}

bool flashmap_block_erased(uint32_t off) {
	return !used_word(g_data.start + off);
}

static void erase_state(int state, uint32_t now) {
	g_erase.state = state;
	g_erase.since = g_erase.read_at = now;
	g_erase.epoch++;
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
static int erase_block(const struct hal_cfi_chip *c, uint32_t start, uint32_t size) {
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
static enum { READ_NOW, READ_LATER, READ_WAITS } beside(uint32_t addr, uint32_t len, uint32_t *epoch) {
	int r = READ_WAITS;

	hal_sched_hold(true);
	uint32_t now = hal_stm_us();
	if (g_erase.state == ERASE_NONE || (addr < g_erase.block + g_erase.block_size &&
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
	*epoch = g_erase.epoch;
	hal_sched_hold(false);
	return r;
}

bool flashmap_read_beside_erase(uint32_t off, void *buf, size_t len) {
	uint8_t *to = buf;
	unsigned tries = 0;

	if (off > g_data.size || len > g_data.size - off)
		return false;
	while (len) {
		uint32_t n = len < BESIDE_BYTES ? len : BESIDE_BYTES, epoch;
		int r = beside(g_data.start + off, n, &epoch);
		if (r == READ_WAITS)
			return false;
		if (r == READ_LATER) {
			hal_msleep(1);
			continue;
		}
		memcpy(to, FLASHMAP_PTR(g_data.start + off), n);
		__asm__ volatile("" ::: "memory");
		if (g_erase.epoch != epoch) {
			if (++tries == BESIDE_TRIES)
				return false;
			continue;
		}
		off += n;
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
			err = erase ? erase_block(c, start, size) : hal_cfi_program(c, addr, src, n);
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
		if (!g_frozen && !hal_cfi_settle())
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
		int err = g_frozen ? HAL_CFI_ERR_REFUSED : hal_cfi_settle();
		if (err) {
			hal_mutex_unlock(&g_op_lock);
			g_hold(false);
			return err;
		}
		return 0;
	}
	hal_mutex_unlock(&g_op_lock);
	g_hold(false);
	return 0;
}

/* The block of a range's first byte: each range is inside one block (an NSG partition is one
 * 256 KiB block, an SG partition one 128 KiB block: eefull_write.h). */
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
