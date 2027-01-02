/* SPDX-License-Identifier: MIT */
/*
 * NOR geometry, write policy and completion (hal/cfi.h). libnor supplies command
 * sequences through cfi-libnor.h. See doc/hw/nor-flash.md for the stock command traces.
 *
 * The command paths use .ramfunc and -mlong-calls, so the waits can
 * call the timer and the OS in flash: those calls happen between command sequences, when the
 * partition being programmed is busy but code fetches from other partitions work
 * (read-while-write). For the same reason the erase's poll, suspend and resume, which only
 * platform/flashmap uses, aren't in SRAM, where room is short.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>

#include "cfi-internal.h"
#include "cfi-libnor.h"

#define CMD_CLEAR_STATUS 0x50
#define CMD_READ_STATUS  0x70
#define CMD_READ_ID      0x90
#define CMD_QUERY        0x98
#define CMD_CONFIRM      0xD0
#define CMD_READ_ARRAY   0xFF
#define CMD_AMD_RESET    0xF0

#define QUERY_ADDR 0x555 /* word address of the CFI query command, as the stock's (fact 23) */
#define ID_LOCK    2    /* identifier word: block lock state */

/* Floors for the timeouts, in case a CFI table gives zero. */
#define MIN_PROGRAM_TIMEOUT_US 10000u
#define MIN_ERASE_TIMEOUT_MS   10000u
/* The M58PR512LE's blank check takes 3.2 ms (typical; no maximum given, fact 38). */
#define BLANK_CHECK_TIMEOUT_US 100000u
#define SUSPEND_TIMEOUT_US     10000u

#define CHUNK_MAX 1024u

static uint32_t g_min_busy_us;
static volatile int g_busy;

/* The operation that outlasted its time limit (STUCK_POLL), or a write buffer the chip never gave
 * (STUCK_RESET: it may still wait for the buffer's word count, so nothing more may be sent). */
enum { STUCK_NONE, STUCK_POLL, STUCK_RESET };
static struct {
	uint8_t state;
	bool amd, erase;
	uint32_t sector, addr;
} g_stuck;

static HAL_ALWAYS_INLINE uint32_t irq_mask(void) {
	return cfi_irq_mask();
}

static HAL_ALWAYS_INLINE void irq_restore(uint32_t cpsr) {
	cfi_irq_restore(cpsr);
}

#if !defined(FW89_RAMBOOT) && !defined(CFI_S66)
/* The phone's data region (hal_cfi_data_open()), closed until then; in SRAM, as this check runs
 * while a die is busy. */
static uint32_t data_start, data_size;
#endif

#ifndef FW89_RAMBOOT
/* Set only by the crash writer (cfi_crash.c) for the time of one call, IRQ and FIQ masked; on
 * SGOLD its region is the one the storage armed (hal_cfi_exit_region()). */
static uint32_t g_exit_start, g_exit_size;

HAL_RAMFUNC void cfi_exit_open(uint32_t start, uint32_t size) {
	g_exit_start = start;
	g_exit_size = size;
}

static HAL_ALWAYS_INLINE bool in_exit(uint32_t addr, uint32_t len) {
	return g_exit_size && addr >= g_exit_start && len <= g_exit_size &&
	       addr - g_exit_start <= g_exit_size - len;
}

#if HAL_CFI_DYB && !defined(FW89_UPDATER)
HAL_RAMFUNC bool cfi_exit_opened(uint32_t addr, uint32_t len) {
	return in_exit(addr, len);
}
#endif
#endif

#ifndef FW89_RAMBOOT
/* The installer's block of the apps area for the time of one program or erase (D111). */
static uint32_t g_apps_start, g_apps_size;
#endif

static struct {
	uint32_t start, size;
} g_eeprom[HAL_CFI_EEPROM_RANGES];

HAL_RAMFUNC void hal_cfi_eeprom_window(unsigned i, uint32_t start, uint32_t size) {
	if (i < HAL_CFI_EEPROM_RANGES) {
		g_eeprom[i].start = start;
		g_eeprom[i].size = size;
	}
}

static HAL_ALWAYS_INLINE bool in_eeprom(uint32_t addr, uint32_t len) {
	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++)
		if (g_eeprom[i].size && addr >= g_eeprom[i].start && len <= g_eeprom[i].size &&
		        addr - g_eeprom[i].start <= g_eeprom[i].size - len)
			return true;
	return false;
}

/* An open EEPROM range inside the block [start, start + size): its first address, where a lock
 * or unlock command may go (the chip takes the block from any of its addresses), or 0. */
static HAL_ALWAYS_INLINE uint32_t eeprom_in_block(uint32_t start, uint32_t size) {
	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++)
		if (g_eeprom[i].size && g_eeprom[i].start >= start && g_eeprom[i].start - start < size)
			return g_eeprom[i].start;
	return 0;
}

#ifdef CFI_S66
/* SGOLD bounds (doc/hw/sgold-flash.md, D116), copied from the storage's map: no flash may be read
 * while a die is busy, so they live in SRAM. */
#ifndef FW89_UPDATER
static bool layout_a;
#endif

static HAL_ALWAYS_INLINE bool within(uint32_t addr, uint32_t len, uint32_t lo, uint32_t hi) {
	return addr >= lo && addr < hi && len <= hi - addr;
}

#define SGOLD_RUNS 9
struct sgold_runs {
	unsigned n;
	struct {
		uint32_t start, end;
	} run[SGOLD_RUNS];
};
#ifndef FW89_UPDATER
/* A layout B stock's volumes, and FW89's own disk on any layout. */
static struct sgold_runs sgold_volumes, sgold_disk;
#endif

static HAL_ALWAYS_INLINE void copy_runs(struct sgold_runs *to, const uint32_t (*runs)[2], unsigned n) {
	to->n = 0;
	for (unsigned i = 0; i < n && i < SGOLD_RUNS; i++) {
		to->run[i].start = runs[i][0];
		to->run[i].end = runs[i][1];
		to->n = i + 1;
	}
}

static HAL_ALWAYS_INLINE bool in_runs(const struct sgold_runs *r, uint32_t addr, uint32_t len) {
	for (unsigned i = 0; i < r->n; i++)
		if (within(addr, len, r->run[i].start, r->run[i].end))
			return true;
	return false;
}

#ifndef FW89_UPDATER
HAL_RAMFUNC void hal_cfi_sgold_volumes(const uint32_t (*runs)[2], unsigned n) {
	copy_runs(&sgold_volumes, runs, n);
}

HAL_RAMFUNC void hal_cfi_sgold_disk(const uint32_t (*runs)[2], unsigned n) {
#ifdef FW89_RAMBOOT
	(void)runs;
	(void)n;
#else
	copy_runs(&sgold_disk, runs, n);
#endif
}

static HAL_ALWAYS_INLINE bool overlaps(uint32_t addr, uint32_t len, uint32_t lo, uint32_t hi) {
	return addr < hi && (addr >= lo || lo - addr < len);
}

/* Never in BCORE or FW89's own windows, nor in the bootcore, EEPROM, EXIT or partition table of the
 * phone's layout (of either while the storage hasn't found it), whatever a map says. */
static HAL_ALWAYS_INLINE bool kept(uint32_t addr, uint32_t len) {
	const bool b = sgold_volumes.n != 0;
	if (overlaps(addr, len, 0xa0000000u, 0xa0020000u) ||
	    overlaps(addr, len, 0xa0080000u, 0xa00a0000u) ||
	    overlaps(addr, len, 0xa0800000u, 0xa0e00000u))
		return true;
	if (!b && (overlaps(addr, len, 0xa0200000u, 0xa0260000u) ||
	           overlaps(addr, len, 0xa0fe0000u, 0xa1000000u)))
		return true;
	return !layout_a && (overlaps(addr, len, 0xa0020000u, 0xa0040000u) ||
	                     overlaps(addr, len, 0xa0200000u, 0xa0220000u) ||
	                     overlaps(addr, len, 0xa1fa0000u, 0xa2000000u));
}

HAL_RAMFUNC void hal_cfi_sgold_layout_a(bool found) {
	layout_a = found;
}

HAL_RAMFUNC __attribute__((noinline)) bool hal_cfi_s66_ffs(uint32_t addr, uint32_t len) {
	if (!len || kept(addr, len))
		return false;
	/* Once there is FW89's disk nothing else is: the apps area may take the end of the stock's (D154). */
	if (sgold_disk.n)
		return (layout_a || sgold_volumes.n) && in_runs(&sgold_disk, addr, len);
	if (layout_a && (within(addr, len, 0xa0260000u, 0xa0800000u) ||
	                 within(addr, len, 0xa1800000u, 0xa2000000u)))
		return true;
	return in_runs(&sgold_volumes, addr, len);
}
#endif
#endif

#if !defined(FW89_RAMBOOT) && !defined(CFI_S66)
static HAL_ALWAYS_INLINE bool in_data(uint32_t addr, uint32_t len) {
	return addr >= data_start && len <= data_size && addr - data_start <= data_size - len;
}

#if HAL_CFI_DYB && !defined(FW89_UPDATER)
HAL_RAMFUNC bool cfi_disk_opened(uint32_t addr, uint32_t len) {
	return in_data(addr, len);
}
#endif
#endif

#ifndef FW89_RAMBOOT
static HAL_ALWAYS_INLINE bool in_apps(uint32_t addr, uint32_t len) {
	return g_apps_size && addr >= g_apps_start && len <= g_apps_size &&
	       addr - g_apps_start <= g_apps_size - len;
}

#if HAL_CFI_DYB
HAL_RAMFUNC bool cfi_apps_opened(uint32_t addr, uint32_t len) {
	return in_apps(addr, len);
}
#endif
#endif

#if !defined(FW89_RAMBOOT) && !defined(CFI_S66)
int hal_cfi_data_open(uint32_t start) {
	const struct fw89_board *b = fw89_board();
	const uint32_t end = b->data_start + b->data_size;

	if (!start) {
		data_start = data_size = 0;
		return 0;
	}
	if (start < b->apps_min || start > b->apps_max || (start - FW89_FLASH_BASE) % b->flash_block)
		return HAL_CFI_ERR_REFUSED;
	data_size = 0;
	data_start = start;
	data_size = end - start;
	return 0;
}
#endif

#ifdef CFI_S66
bool hal_cfi_sgold_die(const struct hal_cfi_chip *c) {
	static const struct {
		uint32_t base;
		uint16_t vendor, device, device2, cmdset;
	} dies[] = {
	        {0xa0000000u, 0x0089, 0x880D, 0, HAL_CFI_CMDSET_INTEL_EXT},
	        {0xa0000000u, 0x0001, 0x227E, 0x2230, HAL_CFI_CMDSET_AMD},
	        {0xa2000000u, 0x0089, 0x880D, 0, HAL_CFI_CMDSET_INTEL_EXT},
	        {0xa2000000u, 0x0089, 0x881C, 0, HAL_CFI_CMDSET_INTEL_EXT},
	        {0xa2000000u, 0x0089, 0x8819, 0, HAL_CFI_CMDSET_INTEL_EXT},
	        {0xa2000000u, 0x0001, 0x227E, 0x2230, HAL_CFI_CMDSET_AMD},
	};

	for (unsigned i = 0; i < sizeof(dies) / sizeof(dies[0]); i++)
		if (c->base == dies[i].base && c->size == 0x2000000u && c->vendor == dies[i].vendor &&
		        c->device == dies[i].device && c->device2 == dies[i].device2 &&
		        c->cmdset == dies[i].cmdset)
			return true;
	return false;
}
#endif

#if defined(CFI_S66) && defined(FW89_UPDATER)
/* All an update may ever write on each layout (doc/hw/sgold-flash.md): FW89's windows and the apps
 * area. On purpose not taken from the board data, which os/updater checks every place against. */
static const uint32_t update_a[][2] = {
        {0xa0080000u, 0xa00a0000u}, {0xa0840000u, 0xa0e00000u}, {0xa1000000u, 0xa1800000u}};
static const uint32_t update_b[][2] = {
        {0xa0080000u, 0xa0200000u}, {0xa0220000u, 0xa0800000u}, {0xa0840000u, 0xa1200000u}};
static struct sgold_runs sgold_update;

void hal_cfi_sgold_update(bool a) {
	copy_runs(&sgold_update, a ? update_a : update_b, 3);
}
#endif

HAL_RAMFUNC int hal_cfi_apps_open(uint32_t start, uint32_t size) {
#ifdef FW89_RAMBOOT
	(void)start;
	(void)size;
	return size ? HAL_CFI_ERR_REFUSED : 0;
#else
	if (size) {
#if defined(CFI_S66) && defined(FW89_UPDATER)
		if (!in_runs(&sgold_update, start, size))
			return HAL_CFI_ERR_REFUSED;
#elif defined(CFI_S66)
		if (kept(start, size) || hal_cfi_s66_ffs(start, size))
			return HAL_CFI_ERR_REFUSED;
#else
		const uint32_t end = start + size, exit = fw89_board()->exit_start;
#ifdef FW89_UPDATER
		const uint32_t first = FW89_FLASH_FW_START;
#else
		const uint32_t first = FW89_FLASH_FW_START + FW89_FLASH_FW_SIZE;
#endif
#ifdef FW89_UPDATER
		const uint32_t top = fw89_board()->apps_min;
#else
		const uint32_t top = data_start;
#endif
		if (end < start || start < first || end > top ||
		        (start < exit + fw89_board()->exit_size && end > exit))
			return HAL_CFI_ERR_REFUSED;
#endif
	}
	g_apps_start = start;
	g_apps_size = size;
	return 0;
#endif
}

HAL_RAMFUNC bool hal_cfi_writable(uint32_t addr, uint32_t len) {
	if (in_eeprom(addr, len))
		return true;
#ifdef FW89_UPDATER
	return in_apps(addr, len);
#elif defined(CFI_S66) && !defined(FW89_RAMBOOT)
	if (in_apps(addr, len))
		return true;
	if (in_exit(addr, len))
		return true;
	return hal_cfi_s66_ffs(addr, len);
#elif defined(CFI_S66)
	return hal_cfi_s66_ffs(addr, len);
#elif defined(FW89_RAMBOOT)
	const struct fw89_board *b = fw89_board();

	for (unsigned i = 0; i < b->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
		if (addr >= v->start && len <= v->size && addr - v->start <= v->size - len)
			return true;
	}
	return false;
#else
	if (in_apps(addr, len))
		return true;
	if (in_exit(addr, len))
		return true;
	return in_data(addr, len);
#endif
}

/* The address sent B0, including a suspend still pending, for the guard and crash writer. */
static volatile uint32_t g_suspended;
/* A program can itself be suspended. Keep the outer address across the inner
 * status checks and lock cycles, including when the panic writer takes over. */
static volatile uint32_t g_outer;

/* The erase of hal_cfi_erase_start(): when it last started to run and how long it ran before. */
static struct {
	uint32_t since, ran, addr;
} g_erase;

static HAL_ALWAYS_INLINE void put(uint32_t addr, uint16_t value) {
	hal_cfi_put(addr, value);
}

static HAL_ALWAYS_INLINE uint16_t get(uint32_t addr) {
	return cfi_get(addr);
}

static HAL_ALWAYS_INLINE bool amd(const struct hal_cfi_chip *chip) {
	return chip->cmdset == HAL_CFI_CMDSET_AMD;
}

HAL_RAMFUNC void hal_cfi_command(uint32_t addr, uint16_t cmd) {
	uint32_t s = irq_mask();

	put(addr, cmd);
	irq_restore(s);
}

HAL_RAMFUNC static void read_array(uint32_t addr) {
	hal_cfi_command(addr, CMD_READ_ARRAY);
}

HAL_RAMFUNC uint16_t hal_cfi_status(uint32_t addr) {
	uint32_t s = irq_mask();

	put(addr, CMD_READ_STATUS);
	uint16_t sr = get(addr);
	put(addr, CMD_READ_ARRAY);
	irq_restore(s);
	return sr;
}

HAL_RAMFUNC int hal_cfi_decode_status(uint16_t sr) {
#ifndef CFI_S66 /* no SGOLD die has these bits, and the stocks don't test them (doc/hw/sgold-flash.md) */
	if (sr & HAL_CFI_SR_REGION_ERR)
		return HAL_CFI_ERR_REGION;
#endif
	if ((sr & (HAL_CFI_SR_PROGRAM_ERR | HAL_CFI_SR_ERASE_ERR)) ==
	        (HAL_CFI_SR_PROGRAM_ERR | HAL_CFI_SR_ERASE_ERR))
		return HAL_CFI_ERR_SEQUENCE;
	if (sr & HAL_CFI_SR_VPP_ERR)
		return HAL_CFI_ERR_VPP;
	if (sr & HAL_CFI_SR_LOCKED)
		return HAL_CFI_ERR_LOCKED;
	if (sr & HAL_CFI_SR_PROGRAM_ERR)
		return HAL_CFI_ERR_PROGRAM;
	if (sr & HAL_CFI_SR_ERASE_ERR)
		return HAL_CFI_ERR_ERASE;
	return 0;
}

const char *hal_cfi_strerror(int err) {
	switch (err) {
		case 0:
			return "ok";
		case HAL_CFI_ERR_PARAM:
			return "bad address or length";
		case HAL_CFI_ERR_NOCHIP:
			return "no CFI flash";
		case HAL_CFI_ERR_LOCKED:
			return "block locked";
		case HAL_CFI_ERR_VPP:
			return "VPP low";
		case HAL_CFI_ERR_PROGRAM:
			return "program failed";
		case HAL_CFI_ERR_ERASE:
			return "erase failed";
		case HAL_CFI_ERR_SEQUENCE:
			return "command sequence error";
		case HAL_CFI_ERR_REGION:
			return "programming region violation";
		case HAL_CFI_ERR_TIMEOUT:
			return "timeout";
		case HAL_CFI_ERR_VERIFY:
			return "verify failed";
		case HAL_CFI_ERR_REFUSED:
			return "outside the writable flash";
		case HAL_CFI_ERR_BUSY:
			return "flash busy";
		case HAL_CFI_ERR_DIRTY:
			return "not blank";
		default:
			return "unknown error";
	}
}

HAL_RAMFUNC void hal_cfi_set_min_busy(uint32_t us) {
	g_min_busy_us = us;
}

HAL_RAMFUNC int hal_cfi_busy(void) {
	return g_busy || g_outer;
}

/*
 * Waits with IRQ enabled until the partition at addr is ready and min_busy has passed since
 * start. The partition is in status mode on entry. Returns the status register, or 0 (bit 7
 * clear) on timeout. An erase's wait sleeps past its first 2 ms, so other threads run (and, in
 * os/bare, the PMIC watchdog is served); a program's polls.
 */
/* The last program's phase, status and time, for hal_cfi_last_status(). */
static uint8_t g_last_phase;
static uint16_t g_last_sr;
static uint32_t g_last_us;

HAL_RAMFUNC static uint16_t wait_ready(
        uint32_t addr, uint32_t start, uint32_t timeout_us, bool sleep) {
	uint32_t min = g_min_busy_us;
	uint16_t sr;

	/* The time comes before each look: a thread held off past the deadline looks once more. */
	for (;;) {
		uint32_t elapsed = hal_stm_us() - start;
		sr = get(addr);
		g_last_sr = sr;
		g_last_us = elapsed;
		if ((sr & HAL_CFI_SR_READY) && elapsed >= min)
			return sr;
		if (elapsed > timeout_us + min)
			return sr & HAL_CFI_SR_READY ? sr : 0;
		if (sleep && elapsed > 2000)
			hal_msleep(1);
	}
}

/* Ends an operation: clears the status register's errors and returns to read-array mode. One that
 * timed out may still be in progress: the chip stays marked busy until hal_cfi_settle() sees it
 * ready. */
HAL_RAMFUNC static int finish(uint32_t addr, uint16_t sr) {
	if (!(sr & HAL_CFI_SR_READY)) {
		g_stuck.amd = false;
		g_stuck.addr = addr;
		g_stuck.state = STUCK_POLL;
		return HAL_CFI_ERR_TIMEOUT;
	}
	int err = hal_cfi_decode_status(sr);
	uint32_t s = irq_mask();

	if (err)
		put(addr, CMD_CLEAR_STATUS);
	put(addr, CMD_READ_ARRAY);
	irq_restore(s);
	g_stuck.state = STUCK_NONE;
	g_busy = 0;
	return err;
}

HAL_RAMFUNC int hal_cfi_settle(void) {
	if (g_stuck.state == STUCK_NONE)
		return 0;
	if (g_stuck.state == STUCK_RESET || g_outer)
		return HAL_CFI_ERR_BUSY;
	if (g_stuck.amd) {
		int r = cfi_amd_poll(g_stuck.sector, g_stuck.addr, g_stuck.erase);
		if (r == 1)
			return HAL_CFI_ERR_BUSY;
		if (!r && g_suspended) {
			hal_cfi_command(g_suspended, CFI_AMD_RESUME);
			g_suspended = 0;
			return HAL_CFI_ERR_BUSY;
		}
		g_suspended = 0;
		g_stuck.state = STUCK_NONE;
		g_busy = 0;
		return 0;
	}
	uint32_t s = irq_mask();
	put(g_stuck.addr, CMD_READ_STATUS);
	uint16_t sr = get(g_stuck.addr);
	irq_restore(s);
	if (!(sr & HAL_CFI_SR_READY))
		return HAL_CFI_ERR_BUSY;
	if (g_suspended && (sr & (HAL_CFI_SR_PROG_SUSPEND | HAL_CFI_SR_ERASE_SUSPEND))) {
		s = irq_mask();
		put(g_suspended, CMD_CONFIRM);
		put(g_suspended, CMD_READ_STATUS);
		g_suspended = 0;
		irq_restore(s);
		return HAL_CFI_ERR_BUSY;
	}
	g_suspended = 0;
	finish(g_stuck.addr, sr);
	return 0;
}

HAL_RAMFUNC static void busy_begin(void) {
	if (!g_outer)
		g_erase.addr = 0;
	g_busy = 1;
}

HAL_RAMFUNC static uint32_t query_byte(uint32_t q, uint32_t index) {
	return get(q + index * 2) & 0xFF;
}

HAL_RAMFUNC static uint32_t query_le(uint32_t q, uint32_t index, unsigned bytes) {
	uint32_t v = 0;

	for (unsigned i = 0; i < bytes; i++)
		v |= query_byte(q, index + i) << (8 * i);
	return v;
}

/* Reads one PRI partition-region list (doc/hw/nor-flash.md fact 5). */
HAL_RAMFUNC static uint32_t parse_partitions(
        uint32_t q, uint32_t pos, bool v14, struct hal_cfi_chip *chip) {
	uint32_t nregions = query_byte(q, pos++);
	uint32_t offset = 0;

	for (uint32_t r = 0; r < nregions; r++) {
		if (v14)
			pos += 2;
		uint32_t parts = query_le(q, pos, 2);
		pos += 2 + 3;
		uint32_t types = query_byte(q, pos++);
		uint32_t part_size = 0;
		for (uint32_t t = 0; t < types; t++) {
			part_size += (query_le(q, pos, 2) + 1) * (query_le(q, pos + 2, 2) * 256);
			pos += 8 + (v14 ? 6 : 0);
		}
		if (chip && chip->nparts < HAL_CFI_MAX_REGIONS && parts) {
			chip->part[chip->nparts++] = (struct hal_cfi_region){offset, parts, part_size};
			offset += parts * part_size;
		}
	}
	return pos;
}

/* Size of the erase block with the given index, counting from the chip's start. */
HAL_RAMFUNC static uint32_t sector_size(const struct hal_cfi_chip *chip, uint32_t index) {
	for (unsigned r = 0; r < chip->nregions; r++) {
		if (index < chip->region[r].count)
			return chip->region[r].size;
		index -= chip->region[r].count;
	}
	return 0;
}

/*
 * The banks of an AMD PRI v1.4 (doc/hw/nor-flash.md fact 28): their count at PRI
 * offset 0x17, then each bank's number of erase blocks. Consecutive banks of one size make one
 * read-while-write partition region.
 */
HAL_RAMFUNC static void parse_banks(uint32_t q, uint32_t pri, struct hal_cfi_chip *chip) {
	uint32_t nbanks = query_byte(q, pri + 0x17), first = 0, offset = 0;

	for (uint32_t b = 0; b < nbanks; b++) {
		uint32_t sectors = query_byte(q, pri + 0x18 + b), size = 0;
		for (uint32_t i = 0; i < sectors; i++)
			size += sector_size(chip, first + i);
		first += sectors;
		struct hal_cfi_region *last = chip->nparts ? &chip->part[chip->nparts - 1] : NULL;
		if (last && last->size == size) {
			last->count++;
		} else if (chip->nparts < HAL_CFI_MAX_REGIONS && size) {
			chip->part[chip->nparts++] = (struct hal_cfi_region){offset, 1, size};
		} else {
			chip->nparts = 0;
			return;
		}
		offset += size;
	}
}

/* One partition for the whole chip unless the partitions found cover it exactly. */
HAL_RAMFUNC static int whole_chip_unless_covered(struct hal_cfi_chip *chip) {
	uint32_t covered = 0;

	for (unsigned i = 0; i < chip->nparts; i++)
		covered += chip->part[i].count * chip->part[i].size;
	if (covered != chip->size) {
		chip->nparts = 1;
		chip->part[0] = (struct hal_cfi_region){0, 1, chip->size};
	}
	return 0;
}

struct erase_times {
	uint32_t typical_us, timeout_us;
};

HAL_RAMFUNC static int read_query(
        uint32_t q, struct hal_cfi_chip *chip, struct erase_times *erase) {
	chip->cmdset = (uint16_t)query_le(q, 0x13, 2);
	if (chip->cmdset != HAL_CFI_CMDSET_INTEL_EXT && chip->cmdset != HAL_CFI_CMDSET_INTEL_PERF &&
	        chip->cmdset != HAL_CFI_CMDSET_AMD)
		return HAL_CFI_ERR_NOCHIP;
	uint32_t pri = query_le(q, 0x15, 2);

	/* The probe runs with interrupts masked. Keep libnor's scratch off the boot stack.
	 * Only the geometry and timing decoders run here, never its generic reset sequence. */
	static nor_die_t probe;
	probe.base = (volatile uint8_t *)(uintptr_t)q;
	if (query_byte(q, 0x27) > 28 || query_le(q, 0x2A, 2) > 10 || !query_le(q, 0x2A, 2) ||
	        !nor_read_geometry(&probe) || probe.region_count > HAL_CFI_MAX_REGIONS ||
	        !nor_read_times(&probe))
		return HAL_CFI_ERR_NOCHIP;
	chip->size = probe.size;
	chip->buffer_size = probe.buffer_size;
	chip->nregions = probe.region_count;
	uint32_t offset = 0;
	for (unsigned r = 0; r < probe.region_count; r++) {
		const nor_region_t *reg = &probe.regions[r];
		chip->region[r] = (struct hal_cfi_region){offset, reg->block_count, reg->block_size};
		offset += reg->block_count * reg->block_size;
	}

	/* Keep the raw maxima for FW89's separate word, buffer and erase timeout floors. */
	chip->word_us = probe.word_program_typical_us;
	chip->buffer_us = probe.program_typical_us;
	erase->typical_us = probe.erase_typical_us;
	unsigned word_factor = query_byte(q, 0x23);
	if (word_factor > NOR_MAX_PROGRAM_EXPONENT ||
	        chip->word_us > (1u << NOR_MAX_PROGRAM_EXPONENT) >> word_factor)
		return HAL_CFI_ERR_NOCHIP;
	chip->word_max_us = chip->word_us << word_factor;
	chip->buffer_max_us = probe.program_timeout_us / NOR_TIMEOUT_MARGIN - NOR_US_PER_MS;
	erase->timeout_us = probe.erase_timeout_us;

	if (query_byte(q, pri) != 'P' || query_byte(q, pri + 1) != 'R' || query_byte(q, pri + 2) != 'I')
		return HAL_CFI_ERR_NOCHIP;
	bool v14 = query_byte(q, pri + 4) >= '4';
	chip->nparts = 0;
	if (chip->cmdset == HAL_CFI_CMDSET_AMD) {
		if (v14) {
			uint32_t erase = query_byte(q, pri + AMD_PRIMARY_ERASE_SUSPEND);
			if (erase == 1 || erase == AMD_ERASE_SUSPEND_PROGRAM)
				chip->features |= HAL_CFI_FEAT_ERASE_SUSPEND;
			chip->program_in_erase = erase == AMD_ERASE_SUSPEND_PROGRAM;
			if (query_byte(q, pri + AMD_PRIMARY_PROGRAM_SUSPEND) == 1)
				chip->features |= HAL_CFI_FEAT_PROGRAM_SUSPEND;
			parse_banks(q, pri, chip);
		}
		return whole_chip_unless_covered(chip);
	}
	chip->features = query_le(q, pri + 5, 4);
	chip->program_in_erase =
	        (chip->features & HAL_CFI_FEAT_ERASE_SUSPEND) &&
	        (query_byte(q, pri + INTEL_PRIMARY_SUSPEND_COMMANDS) & INTEL_SUSPEND_COMMAND_PROGRAM);
	uint32_t pos = pri + 0x0E;
	if (chip->features & HAL_CFI_FEAT_PROTECTION) {
		uint32_t fields = query_byte(q, pos++);
		pos += fields ? 4 + (fields - 1) * 10 : 0;
	}
	if (chip->features & HAL_CFI_FEAT_PARTITIONS) {
		pos++; /* page-mode read capability */
		pos += 1 + query_byte(q, pos);
		parse_partitions(q, pos, v14, chip);
	}
	return whole_chip_unless_covered(chip);
}

HAL_RAMFUNC int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *chip) {
	if (query & 0xFFFF)
		return HAL_CFI_ERR_PARAM;
	for (size_t i = 0; i < sizeof(*chip); i++)
		((uint8_t *)chip)[i] = 0;

	/* CFI Query first, from whatever mode the chip is in, as the stock (fact 23): an AMD chip
	 * takes no Read Array (0xFF) outside a query or autoselect. */
	uint32_t s = irq_mask();
	put(query + QUERY_ADDR * 2, CMD_QUERY);
	/* No further command without an answer (SK65 A0094AA0). */
	if (query_byte(query, 0x10) != 'Q' || query_byte(query, 0x11) != 'R' ||
	        query_byte(query, 0x12) != 'Y') {
		irq_restore(s);
		return HAL_CFI_ERR_NOCHIP;
	}
	struct erase_times erase;
	int ret = read_query(query, chip, &erase);
	if (ret) {
		put(query, CMD_READ_ARRAY);
		irq_restore(s);
		return ret;
	}
	if (amd(chip)) {
		cfi_set_amd(query);
		put(query, CMD_AMD_RESET);
		irq_restore(s);
		uint64_t id = cfi_amd_id(query);
		chip->vendor = (uint16_t)(id >> 32);
		chip->device = (uint16_t)(id >> 16);
		chip->device2 = (uint16_t)id;
		if (!cfi_s29ws256n(chip)) {
			chip->features &= ~HAL_CFI_FEAT_ERASE_SUSPEND;
			chip->program_in_erase = false;
		}
	} else {
		put(query, CMD_READ_ID);
		chip->vendor = get(query);
		chip->device = get(query + 2);
		put(query, CMD_READ_ARRAY);
		irq_restore(s);
	}

	/* Division can call __udivsi3 in flash. Wait until the die is back in read mode. */
	chip->erase_ms = erase.typical_us / NOR_US_PER_MS;
	chip->erase_max_ms = erase.timeout_us / (NOR_TIMEOUT_MARGIN * NOR_US_PER_MS);
	chip->base = query & ~(chip->size - 1);
	return 0;
}

HAL_RAMFUNC static int find(const struct hal_cfi_region *r, unsigned n, uint32_t base,
        uint32_t addr, uint32_t *start, uint32_t *size) {
	uint32_t off = addr - base;

	for (unsigned i = 0; i < n; i++) {
		if (off >= r[i].offset && off - r[i].offset < r[i].count * r[i].size) {
			uint32_t in = (off - r[i].offset) / r[i].size;
			*start = base + r[i].offset + in * r[i].size;
			*size = r[i].size;
			return 0;
		}
	}
	return HAL_CFI_ERR_PARAM;
}

HAL_RAMFUNC int hal_cfi_block(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size) {
	return find(chip->region, chip->nregions, chip->base, addr, start, size);
}

HAL_RAMFUNC int hal_cfi_partition(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size) {
	return find(chip->part, chip->nparts, chip->base, addr, start, size);
}

HAL_RAMFUNC static bool in_chip(const struct hal_cfi_chip *chip, uint32_t addr, size_t len) {
	return addr >= chip->base && addr - chip->base < chip->size &&
	       len <= chip->size - (addr - chip->base);
}

HAL_RAMFUNC int hal_cfi_lock_state(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	if (amd(chip))
		return cfi_amd_protected(start);
	uint32_t s = irq_mask();
	put(start, CMD_READ_ID);
	int state = get(start + ID_LOCK * 2) & 3;
	put(start, CMD_READ_ARRAY);
	irq_restore(s);
	return state;
}

/* Only the command set is consulted for an array program. These descriptors must be
 * readable even during panic recovery, when flash reads can return status. */
static nor_die_t g_m18 = {.command_set = NOR_COMMAND_SET_INTEL_M18};
static nor_die_t g_extended = {.command_set = NOR_COMMAND_SET_INTEL_EXTENDED};

HAL_RAMFUNC void cfi_lock_start(uint32_t addr, bool locked) {
	nor_block_t block;
	block.offset = addr;
	block.is_efa = false;
	put(addr, CMD_CLEAR_STATUS);
	intel_set_lock(&g_extended, &block, locked);
}

HAL_RAMFUNC static int lock_command(
        const struct hal_cfi_chip *chip, uint32_t addr, bool locked) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size)) {
		uint32_t at = eeprom_in_block(start, size);
		if (!at || amd(chip))
			return HAL_CFI_ERR_REFUSED;
		start = at & ~1u;
	}
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	if (amd(chip))
		return !locked && cfi_amd_protected(start) ? HAL_CFI_ERR_LOCKED : 0;
	busy_begin();
	uint32_t s = irq_mask();
	cfi_lock_start(start, locked);
	irq_restore(s);
	return finish(start, wait_ready(start, hal_stm_us(), MIN_PROGRAM_TIMEOUT_US, false));
}

HAL_RAMFUNC int hal_cfi_unlock(const struct hal_cfi_chip *chip, uint32_t addr) {
	return lock_command(chip, addr, false);
}

HAL_RAMFUNC int hal_cfi_lock(const struct hal_cfi_chip *chip, uint32_t addr) {
	return lock_command(chip, addr, true);
}

HAL_RAMFUNC static uint32_t program_timeout(const struct hal_cfi_chip *chip) {
	uint32_t t = 2 * chip->buffer_max_us;

	return t > MIN_PROGRAM_TIMEOUT_US ? t : MIN_PROGRAM_TIMEOUT_US;
}

HAL_RAMFUNC static uint32_t erase_timeout_us(const struct hal_cfi_chip *chip) {
	uint32_t timeout_ms = 2 * chip->erase_max_ms;

	return (timeout_ms < MIN_ERASE_TIMEOUT_MS ? MIN_ERASE_TIMEOUT_MS : timeout_ms) * 1000u;
}

HAL_RAMFUNC static int amd_stuck(uint32_t sector, uint32_t addr, bool erase) {
	g_stuck.amd = true;
	g_stuck.erase = erase;
	g_stuck.sector = sector;
	g_stuck.addr = addr;
	g_stuck.state = STUCK_POLL;
	return HAL_CFI_ERR_TIMEOUT;
}

HAL_RAMFUNC static void await_status(void) {
	uint32_t start = hal_stm_us();

	/* Stock Spansion delay after a buffer confirm or sector erase (fact 33). */
	while (hal_stm_us() - start < 4u)
		;
}

HAL_RAMFUNC static int verify(uint32_t addr, const uint8_t *src, uint32_t words) {
	for (uint32_t i = 0; i < words; i++) {
		if (get(addr + i * 2) != (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8)))
			return HAL_CFI_ERR_VERIFY;
	}
	return 0;
}

/* Finish short tails without a restart. Bound extra restarts for low-latency IRQs on M18. */
#define LOAD_FINISH             8u
#define LOAD_RESTARTS           8u
#define LOAD_MAX_RESTARTS      32u
#define LOAD_PRIORITY_RETRY_US 3000u

static uint32_t g_load_us, g_load_restarts;

void hal_cfi_load_stats(uint32_t *longest_us, uint32_t *restarts) {
	*longest_us = g_load_us;
	*restarts = g_load_restarts;
}

HAL_RAMFUNC static void load_unmask(uint32_t s, uint32_t since) {
	uint32_t us = cfi_time_us() - since;

	if (us > g_load_us)
		g_load_us = us;
	irq_restore(s);
}

/*
 * The stock's address for breaking off a load at ADDR, in another block of the same partition; 0
 * where the MMU may refuse the write: outside the disk flash is read-only but for the block being
 * written (memprot_flash_open).
 */
HAL_RAMFUNC static uint32_t abort_address(uint32_t addr) {
#if defined(CFI_S66) || defined(FW89_UPDATER)
	(void)addr;
	return 0;
#else
	uint32_t other = addr ^ 0x40000u;
	/* M18 abort writes the partner block. Never use a paused erase as that partner. */
	if (g_outer && (other & ~0x3ffffu) == g_outer)
		return 0;
#ifdef FW89_RAMBOOT
	return hal_cfi_writable(other, 2) ? other : 0;
#else
	return other >= data_start && other - data_start < data_size ? other : 0;
#endif
#endif
}

/* The panic writer cannot call memset in flash. Build only the fields the command
 * driver needs, for aligned, complete words. libnor prepares its own disk programs. */
HAL_RAMFUNC static void prepare_words(
        nor_program_t *p, uint32_t addr, const uint8_t *src, uint32_t len) {
	p->offset = addr;
	p->data = src;
	p->word_count = len / 2;
	p->first_word = (uint16_t)(src[0] | src[1] << 8);
	p->last_word = (uint16_t)(src[len - 2] | src[len - 1] << 8);
}

HAL_RAMFUNC static int load_program(
        const struct hal_cfi_chip *chip, nor_program_t *p, enum cfi_program_mode mode) {
	const nor_die_t *die = chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF ? &g_m18 : &g_extended;
	uint32_t other = mode == CFI_BUFFER ? abort_address(p->offset) : 0;
	p->buffered = mode != CFI_WORD;
	/* Both the synchronous and scheduled paths supply complete words. */
	p->data_words = p->word_count;
	if (mode == CFI_EXIT_BUFFER)
		p->word_count = chip->buffer_size / 2;
	uint32_t s = irq_mask(), since = cfi_time_us();
	nor_status_t result;

	if (amd(chip)) {
		result = amd_program_start(die, NOR_SPACE_ARRAY, p);
	} else {
		result = intel_program_start(die, NOR_SPACE_ARRAY, p);
		unsigned max_restarts = die == &g_m18 ? LOAD_MAX_RESTARTS : LOAD_RESTARTS;
		unsigned min_priority = HAL_IRQ_PRIO_MIN;
		unsigned restarts = 0;
		uint32_t priority_since = 0;
		while (result == NOR_STATUS_DONE && p->filled_count < p->word_count) {
			if (other && p->filled_count + LOAD_FINISH <= p->word_count &&
			        restarts < max_restarts && cfi_irq_waiting(s, min_priority) &&
			        (restarts < LOAD_RESTARTS || cfi_time_us() - priority_since < LOAD_PRIORITY_RETRY_US)) {
				intel_program_abort(die, p);
				load_unmask(s, since);
				restarts++;
				g_load_restarts++;
				s = irq_mask();
				since = cfi_time_us();
				if (restarts == LOAD_RESTARTS) {
					min_priority = HAL_IRQ_PRIO_LOW_LATENCY;
					priority_since = since;
				}
				result = intel_program_start(die, NOR_SPACE_ARRAY, p);
			} else {
				intel_program_fill(die, p);
			}
		}
	}
	load_unmask(s, since);
	return result == NOR_STATUS_DONE ? 0 : HAL_CFI_ERR_TIMEOUT;
}

HAL_RAMFUNC int cfi_program_start(const struct hal_cfi_chip *chip, uint32_t addr,
        const uint8_t *src, uint32_t len, enum cfi_program_mode mode) {
	nor_program_t p;
	prepare_words(&p, addr, src, len);
	return load_program(chip, &p, mode);
}

HAL_RAMFUNC static int launch(const struct hal_cfi_chip *chip, nor_program_t *p, bool buffered) {
	busy_begin();
	g_last_phase = buffered ? HAL_CFI_PHASE_BUFFER_SETUP : HAL_CFI_PHASE_WORD;
	if (load_program(chip, p, buffered ? CFI_BUFFER : CFI_WORD)) {
		g_last_sr = 0;
		g_last_us = 0;
		g_stuck.state = STUCK_RESET;
		return HAL_CFI_ERR_TIMEOUT;
	}
	if (amd(chip) && buffered)
		await_status();
	if (buffered)
		g_last_phase = HAL_CFI_PHASE_BUFFER;
	return 0;
}

/* Synchronous callers already own the bus (or run alone in the RAM updater).
 * Code and interrupt handlers never execute from the target partition. The
 * guarded load masks only its command sequence. Panic recovery has its own
 * SRAM-only path and does not touch this descriptor. */
static struct {
	nor_die_t die;
	const struct hal_cfi_chip *chip;
	uint32_t block, addr, since;
	bool buffered, erase;
} sync_io;

uint32_t nor_impl_get_time_us(void) {
	return hal_stm_us();
}

void nor_impl_sleep_us(uint32_t us) {
	(void)us;
	if (sync_io.erase && hal_stm_us() - sync_io.since > 2000u)
		hal_msleep(1);
}

bool nor_impl_is_code(const nor_die_t *die, uint32_t offset, uint32_t size) {
	(void)die;
	(void)offset;
	(void)size;
	return false;
}

void nor_impl_lock(nor_die_t *die, bool mask_irq) {
	(void)die;
	(void)mask_irq;
}

void nor_impl_unlock(nor_die_t *die, bool mask_irq) {
	(void)die;
	(void)mask_irq;
}

bool nor_impl_wait_irq(uint32_t us) {
	(void)us;
	return false;
}

static nor_status_t sync_launch(const nor_die_t *die, nor_space_t space, nor_program_t *program) {
	(void)die;
	(void)space;
	int err = launch(sync_io.chip, program, sync_io.buffered);
	sync_io.since = hal_stm_us();
	return err ? NOR_STATUS_TIMEOUT : NOR_STATUS_DONE;
}

static void erase_launch(const struct hal_cfi_chip *chip, const nor_block_t *block);

static void sync_erase_launch(const nor_die_t *die, const nor_block_t *block) {
	(void)die;
	erase_launch(sync_io.chip, block);
	sync_io.since = g_erase.since;
}

static nor_status_t sync_status(const nor_die_t *die, const nor_operation_t *op, uint16_t *sr) {
	uint32_t us = hal_stm_us() - sync_io.since;
	if (!sync_io.erase)
		g_last_us = us;
	if (us < g_min_busy_us)
		return NOR_STATUS_BUSY;
	if (amd(sync_io.chip)) {
		int r = cfi_amd_poll(sync_io.block, op->status_offset, sync_io.erase);
		if (r == 1)
			return NOR_STATUS_BUSY;
		if (r == HAL_CFI_ERR_SEQUENCE)
			return NOR_STATUS_SEQUENCE_ERROR;
		return r ? NOR_STATUS_PROGRAM_FAILED : NOR_STATUS_DONE;
	}
	/* Intel status is read at the first address of a buffered program. */
	*sr = get(sync_io.addr);
	if (!(*sr & HAL_CFI_SR_READY))
		return NOR_STATUS_BUSY;
	(void)die;
	return intel_decode_status(*sr);
}

static void leave_busy(const nor_die_t *die, uint32_t addr);

static const nor_driver_t sync_driver = {.program_start = sync_launch,
        .erase_start = sync_erase_launch,
        .get_status = sync_status,
        .reset = leave_busy};

static void sync_setup(const struct hal_cfi_chip *chip, uint32_t addr, uint32_t block, bool erase) {
	sync_io.chip = chip;
	sync_io.addr = addr;
	sync_io.block = block;
	sync_io.erase = erase;
	nor_die_t *d = &sync_io.die;
	d->driver = &sync_driver;
	d->operations[NOR_OPERATION_PROGRAM].type = NOR_OPERATION_PROGRAM;
	d->operations[NOR_OPERATION_ERASE].type = NOR_OPERATION_ERASE;
	/* Command offsets are absolute, already checked against this die and the guard. */
	d->size = chip->base + chip->size;
	d->partition_size = chip->size;
	d->program_unit = 2;
	d->buffer_size = chip->buffer_size;
	d->program_timeout_us = program_timeout(chip) + g_min_busy_us;
	d->erase_timeout_us = erase_timeout_us(chip) + g_min_busy_us;
}

static int sync_result(nor_result_t r, uint32_t last) {
	if (r.status == NOR_STATUS_INVALID)
		return HAL_CFI_ERR_PARAM;
	if (r.status == NOR_STATUS_TIMEOUT) {
		if (g_stuck.state == STUCK_RESET)
			return HAL_CFI_ERR_TIMEOUT;
		return amd(sync_io.chip) ? amd_stuck(sync_io.block, last, sync_io.erase)
		                         : finish(sync_io.addr, 0);
	}
	if (!amd(sync_io.chip)) {
		g_last_sr = r.device_status;
		return finish(sync_io.addr, r.device_status);
	}
	g_busy = 0;
	if (r.status == NOR_STATUS_DONE)
		return 0;
	if (r.status == NOR_STATUS_SEQUENCE_ERROR)
		return HAL_CFI_ERR_SEQUENCE;
	return sync_io.erase ? HAL_CFI_ERR_ERASE : HAL_CFI_ERR_PROGRAM;
}

static int program_one(const struct hal_cfi_chip *chip, uint32_t addr, const uint8_t *src,
        uint32_t len, bool buffered) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	sync_setup(chip, addr, start, false);
	sync_io.buffered = buffered;
	return sync_result(nor_sync_program(&sync_io.die, addr, src, len), addr + len - 2);
}

HAL_RAMFUNC int hal_cfi_program_word(
        const struct hal_cfi_chip *chip, uint32_t addr, uint16_t value) {
	uint32_t start, size;
	uint8_t data[] = {(uint8_t)value, (uint8_t)(value >> 8)};

	if ((addr & 1) || !in_chip(chip, addr, 2) || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(addr, 2))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	int err = program_one(chip, addr, data, 2, false);
	if (!err && (get(addr) & value) != get(addr))
		err = HAL_CFI_ERR_VERIFY;
	return err;
}

/*
 * A range that already holds data gets single-word programs of the words that change, as the
 * stock EL71/E71 firmware changes state words in place (doc/hw/nor-flash.md fact 37); a buffered
 * program over a programmed A half timed out on the first E71 (doc/hw/board-e71.md fact 5).
 */
HAL_RAMFUNC static bool holds_data(uint32_t addr, uint32_t words) {
	for (uint32_t i = 0; i < words; i++)
		if (get(addr + i * 2) != 0xFFFF)
			return true;
	return false;
}

/* Both the synchronous writer and the disk scheduler use the same buffer boundaries, skip
 * identical bytes and check the whole buffer after the last word. */
struct span {
	const struct hal_cfi_chip *chip;
	const uint8_t *src;
	uint32_t addr, left, chunk, pos, size;
	bool buffered;
};

HAL_RAMFUNC static int prepare(struct span *p, const struct hal_cfi_chip *chip, uint32_t addr,
        const void *src, size_t len) {
	if ((addr & 1) || (len & 1) || !src || !in_chip(chip, addr, len))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(addr, (uint32_t)len))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	p->chip = chip;
	p->src = src;
	p->addr = addr;
	p->left = len;
	p->chunk = p->pos = p->size = 0;
	return 0;
}

/* 1 for a command at pos of size bytes, 0 for the end, or a verification error. */
HAL_RAMFUNC static int next_command(struct span *p) {
	while (p->left) {
		bool issued = p->chunk != 0;
		if (!issued) {
			uint32_t buf = p->chip->buffer_size;
			uint32_t room = buf - (p->addr & (buf - 1u));
			p->chunk = p->left < room ? p->left : room;
			if (p->chunk > CHUNK_MAX)
				p->chunk = CHUNK_MAX;
			p->pos = 0;
			p->buffered = amd(p->chip) || !holds_data(p->addr, p->chunk / 2);
			p->size = p->buffered ? p->chunk : 2;
		} else {
			p->pos += p->size;
		}
		while (p->pos < p->chunk) {
			if (verify(p->addr + p->pos, p->src + p->pos, p->size / 2))
				return 1;
			p->pos += p->size;
		}
		if (issued && verify(p->addr, p->src, p->chunk / 2))
			return HAL_CFI_ERR_VERIFY;
		p->src += p->chunk;
		p->addr += p->chunk;
		p->left -= p->chunk;
		p->chunk = 0;
	}
	return 0;
}

HAL_RAMFUNC int hal_cfi_program(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len) {
	struct span p;
	int err = prepare(&p, chip, addr, src, len);
	while (!err && (err = next_command(&p)) == 1)
		err = program_one(chip, p.addr + p.pos, p.src + p.pos, p.size, p.buffered);
	return err;
}

/*
 * Only data blocks outside the executing partition use the scheduler. One writer owns the
 * range from start to the last next, including verification. It publishes only the interval
 * between confirm and the final poll to readers. The other writers (including panic and the
 * updater) never enter this code.
 */
static struct {
	struct span span;
	nor_die_t die;
	uint32_t block, block_size, part;
} disk;

/* Load with the same IRQ checkpoints and abort limits as the synchronous path. By the time
 * libnor sees RUNNING, the buffer has been confirmed and the AMD status delay has passed. */
static nor_status_t disk_start(const nor_die_t *die, nor_space_t space, nor_program_t *p) {
	(void)die;
	(void)space;
	return launch(disk.span.chip, p, disk.span.buffered) ? NOR_STATUS_TIMEOUT : NOR_STATUS_DONE;
}

/* A timeout is handled by hal_cfi_settle(). The chip still owns the bus in this partition. */
static void leave_busy(const nor_die_t *die, uint32_t addr) {
	(void)die;
	(void)addr;
}

/* Keep DQ6 pairs indivisible. libnor's default AMD error probe would enter protection modes. */
static nor_status_t disk_amd_status(const nor_die_t *die, const nor_operation_t *op, uint16_t *sr) {
	(void)die;
	(void)sr;
	int r = cfi_amd_poll(disk.block, op->status_offset, false);
	if (r == 1)
		return NOR_STATUS_BUSY;
	if (r)
		return r == HAL_CFI_ERR_SEQUENCE ? NOR_STATUS_SEQUENCE_ERROR : NOR_STATUS_PROGRAM_FAILED;
	return op->state == NOR_OPERATION_SUSPENDING ? NOR_STATUS_SUSPENDED : NOR_STATUS_DONE;
}

/* Keep the panic writer's address in step with the commands. Leave interrupts
 * enabled for the scheduler's state checks and the wait, except for DQ6 pairs. */
static void disk_suspend(const nor_die_t *die, const nor_operation_t *op) {
	bool spansion = amd(disk.span.chip);
	uint32_t s = irq_mask();
	g_suspended = op->result.offset;
	if (spansion)
		amd_suspend(die, op);
	else
		intel_suspend(die, op);
	irq_restore(s);
}

static void disk_resume(const nor_die_t *die, const nor_operation_t *op) {
	bool spansion = amd(disk.span.chip);
	uint32_t s = irq_mask();
	if (spansion)
		amd_resume(die, op);
	else
		intel_resume(die, op);
	g_suspended = 0;
	irq_restore(s);
}

static const nor_driver_t disk_intel = {
        .program_start = disk_start, .get_status = intel_get_status, .reset = leave_busy,
        .suspend = disk_suspend, .resume = disk_resume};
static const nor_driver_t disk_amd = {
        .program_start = disk_start, .get_status = disk_amd_status, .reset = leave_busy,
        .is_suspend_ambiguous = true, .suspend = disk_suspend, .resume = disk_resume};

static nor_operation_t *program_op(void) {
	return &disk.die.operations[NOR_OPERATION_PROGRAM];
}

static int disk_end(int err) {
	disk.die.operations[NOR_OPERATION_ERASE].state = NOR_OPERATION_IDLE;
	disk.span.chip = NULL;
	return err;
}

int hal_cfi_program_next(void) {
	struct span *p = &disk.span;
	nor_operation_t *op = program_op();
	if (!p->chip || g_busy || op->state != NOR_OPERATION_IDLE)
		return HAL_CFI_ERR_BUSY;
	int r = next_command(p);
	if (r != 1)
		return disk_end(r);
	uint32_t at = p->addr + p->pos;
	if (nor_get_access(&disk.die, NOR_OPERATION_PROGRAM, at - disk.part, p->size) !=
	        NOR_ACCESS_READY)
		return disk_end(HAL_CFI_ERR_BUSY);
	if (nor_program_start_in_parts(&disk.die, at, p->src + p->pos, p->size) != NOR_STATUS_DONE)
		return disk_end(HAL_CFI_ERR_TIMEOUT);

	/* One partition at a time, even where the geometry changes across a die. libnor's read
	 * exclusion is for the entire target block, in coordinates relative to this partition.
	 * The command and status offsets stay CPU addresses. */
	op->block.offset = disk.block - disk.part;
	op->block.size = disk.block_size;
	if (!amd(p->chip))
		op->status_offset = at;
	op->is_timed = true;
	op->run_start_us = hal_stm_us();
	disk.die.can_suspend_program = (p->chip->features & HAL_CFI_FEAT_PROGRAM_SUSPEND) &&
	        (!amd(p->chip) || cfi_s29ws256n(p->chip));
	return 1;
}

int hal_cfi_program_start(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len) {
	if (disk.span.chip)
		return HAL_CFI_ERR_BUSY;
	int err = prepare(&disk.span, chip, addr, src, len);
	if (err)
		return err;
	if (g_busy)
		return disk_end(HAL_CFI_ERR_BUSY);
	nor_die_t *d = &disk.die;
	if (hal_cfi_block(chip, addr, &disk.block, &disk.block_size) ||
	        len > disk.block_size - (addr - disk.block) ||
	        hal_cfi_partition(chip, addr, &disk.part, &d->partition_size) ||
	        disk.block < disk.part || disk.block + disk.block_size > disk.part + d->partition_size)
		return disk_end(HAL_CFI_ERR_PARAM);
	d->driver = amd(chip) ? &disk_amd : &disk_intel;
	d->operations[NOR_OPERATION_PROGRAM].type = NOR_OPERATION_PROGRAM;
	d->operations[NOR_OPERATION_ERASE].type = NOR_OPERATION_ERASE;
	d->can_program_in_erase_suspend = chip->program_in_erase;
	d->can_suspend_nested_program = !amd(chip);
	if (g_outer) {
		uint32_t base, size;
		if (!chip->program_in_erase || g_outer - disk.part >= d->partition_size ||
		        hal_cfi_block(chip, g_outer, &base, &size) || base == disk.block)
			return disk_end(HAL_CFI_ERR_BUSY);
		nor_operation_t *outer = &d->operations[NOR_OPERATION_ERASE];
		outer->state = NOR_OPERATION_SUSPENDED;
		outer->space = NOR_SPACE_ARRAY;
		outer->block = (nor_block_t){.offset = base - disk.part, .size = size};
	}
	d->word_program_typical_us = chip->word_us;
	d->program_typical_us = chip->buffer_us;
	d->program_timeout_us = program_timeout(chip) + g_min_busy_us;
	return hal_cfi_program_next();
}

void hal_cfi_program_resume(void) {
	nor_operation_t *op = program_op();
	if (op->state != NOR_OPERATION_SUSPENDED)
		return;
	nor_resume(&disk.die, NOR_OPERATION_PROGRAM);
	op->is_timed = true;
	op->run_start_us = hal_stm_us();
}

int hal_cfi_program_poll(void) {
	nor_operation_t *op = program_op();
	if (op->state == NOR_OPERATION_IDLE)
		return HAL_CFI_ERR_PARAM;
	uint32_t now = hal_stm_us();
	g_last_us = op->active_us + (now - op->run_start_us);
	if (g_last_us < g_min_busy_us && op->state == NOR_OPERATION_RUNNING)
		return 1;
	nor_result_t r = nor_poll(&disk.die, NOR_OPERATION_PROGRAM, now);
	if (r.status == NOR_STATUS_BUSY)
		return 1;
	if (r.status == NOR_STATUS_SUSPENDED) {
		/* A late acknowledgement after the reader stopped waiting. */
		hal_cfi_program_resume();
		return 1;
	}
	g_last_sr = r.device_status;
	if (r.status == NOR_STATUS_TIMEOUT) {
		int err = amd(disk.span.chip) ? amd_stuck(disk.block, op->status_offset, false)
		                              : finish(op->status_offset, 0);
		return disk_end(err);
	}
	g_suspended = 0;
	g_busy = 0;
	if (r.status == NOR_STATUS_DONE)
		return 0;
	if (!amd(disk.span.chip))
		return disk_end(hal_cfi_decode_status(r.device_status));
	return disk_end(r.status == NOR_STATUS_SEQUENCE_ERROR ? HAL_CFI_ERR_SEQUENCE
	                                                     : HAL_CFI_ERR_PROGRAM);
}

/* Never hold off another task for the program timeout. A reader that misses this bound
 * defers to the writer. No further suspend request goes to this command after a resume. */
#define PROGRAM_SUSPEND_US 200u

enum hal_cfi_access hal_cfi_program_access(uint32_t addr, uint32_t len, bool suspend) {
	nor_operation_t *op = program_op();
	/* While waiting for a late acknowledgement libnor still admits other partitions.
	 * A finished command may have timed out, so let the writer settle it first. */
	if ((op->state != NOR_OPERATION_RUNNING && op->state != NOR_OPERATION_SUSPENDING) ||
	        !len || len > UINT32_MAX - addr)
		return HAL_CFI_WAIT;
	nor_access_t access = nor_get_read_access(&disk.die, addr - disk.part, len);
	if (access == NOR_ACCESS_READY)
		return HAL_CFI_READ;
	if (access != NOR_ACCESS_NEEDS_SUSPEND || !suspend || g_min_busy_us)
		return HAL_CFI_WAIT;

	nor_status_t status = nor_suspend_start(&disk.die, hal_stm_us());
	disk.die.can_suspend_program = false;
	if (status != NOR_STATUS_DONE || op->state != NOR_OPERATION_SUSPENDING)
		return HAL_CFI_WAIT;
	uint32_t start = hal_stm_us();
	if (amd(disk.span.chip)) {
		while (hal_stm_us() - start < CFI_AMD_SUSPEND_US)
			;
	}
	/* Recheck the chip at the deadline. An interrupt after a busy sample may have
	 * used up the rest of the wait while the flash acknowledged the request. */
	for (;;) {
		uint32_t now = hal_stm_us();
		if (nor_suspend_poll(&disk.die, now) != NOR_STATUS_BUSY)
			break;
		if (now - start >= PROGRAM_SUSPEND_US)
			return HAL_CFI_SUSPEND_TIMEOUT;
	}
	if (op->state == NOR_OPERATION_SUSPENDED)
		return HAL_CFI_SUSPENDED;
	/* Completion raced the suspend. Leave the result for the writer's poll. */
	if (op->result.status != NOR_STATUS_TIMEOUT)
		g_suspended = 0;
	return HAL_CFI_WAIT;
}

HAL_RAMFUNC int hal_cfi_erase_start(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	nor_block_t block = {.offset = start, .size = size};
	erase_launch(chip, &block);
	return 0;
}

static void erase_launch(const struct hal_cfi_chip *chip, const nor_block_t *block) {
	busy_begin();
	g_erase.ran = 0;
	g_erase.addr = block->offset;
	g_outer = g_suspended = 0;
	uint32_t s = irq_mask();
	if (amd(chip))
		amd_erase_start(&g_extended, block);
	else
		intel_erase_start(&g_extended, block);
	irq_restore(s);
	if (amd(chip))
		await_status();
	g_erase.since = hal_stm_us();
}

/* An AMD chip ignores an erase of a protected sector: the sector must read erased afterwards. */
HAL_RAMFUNC static int erased(uint32_t start, uint32_t size) {
	for (uint32_t off = 0; off < size; off += 2) {
		if (get(start + off) != 0xFFFF)
			return HAL_CFI_ERR_VERIFY;
	}
	return 0;
}

static bool amd_erase_paused(uint32_t start);

int hal_cfi_poll(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (g_outer || disk.span.chip || start != g_erase.addr)
		return HAL_CFI_ERR_BUSY;
	/* The time comes before the look, as in wait_ready(). */
	uint32_t ran = g_erase.ran + (hal_stm_us() - g_erase.since);
	bool late = ran > erase_timeout_us(chip) + g_min_busy_us;
	if (ran < g_min_busy_us)
		return 1;
	if (amd(chip)) {
		int r = cfi_amd_poll(start, start, true);
		if (r == 1 && late)
			return amd_stuck(start, start, true);
		if (!r && g_suspended && amd_erase_paused(start)) {
			g_erase.ran = ran;
			return hal_cfi_resume(chip, start) ? HAL_CFI_ERR_ERASE : 1;
		}
		if (r != 1)
			g_suspended = g_busy = 0;
		return r ? r : erased(start, size);
	}
	uint32_t s = irq_mask();
	put(start, CMD_READ_STATUS);
	uint16_t sr = get(start);
	irq_restore(s);
	if (!(sr & HAL_CFI_SR_READY))
		return late ? finish(start, 0) : 1;
	/* A suspend that came after hal_cfi_suspend() gave up on it. */
	if (sr & HAL_CFI_SR_ERASE_SUSPEND) {
		g_erase.ran = ran;
		return hal_cfi_resume(chip, addr) ? HAL_CFI_ERR_ERASE : 1;
	}
	g_suspended = 0;
	return finish(start, sr);
}

HAL_RAMFUNC int hal_cfi_erase(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	nor_block_t block = {.offset = start, .size = size};
	sync_setup(chip, start, start, true);
	int err = sync_result(nor_sync_erase(&sync_io.die, &block), start);
	return !err && amd(chip) ? erased(start, size) : err;
}

HAL_RAMFUNC int hal_cfi_blank_check(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (chip->cmdset != HAL_CFI_CMDSET_INTEL_PERF || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	busy_begin();
	uint32_t s = irq_mask();
	nor_block_t block = {.offset = start, .size = size};
	intel_blank_check_start(&g_m18, &block);
	irq_restore(s);
	int err = finish(start, wait_ready(start, hal_stm_us(), BLANK_CHECK_TIMEOUT_US, false));
	if (err == HAL_CFI_ERR_ERASE)
		return 0;
	return err ? err : 1;
}

/* DQ6 stopped toggling on both completion and suspend. Only the suspended
 * sector toggles DQ2. No resume is sent if completion won the race. */
static bool amd_erase_paused(uint32_t start) {
	uint32_t s = irq_mask();
	uint16_t first = get(start);
	uint16_t changed = first ^ get(start);
	irq_restore(s);
	return (changed & (CFI_AMD_DQ6 | 4u)) == 4u;
}

int hal_cfi_suspend(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (!(chip->features & HAL_CFI_FEAT_ERASE_SUSPEND) || (amd(chip) && !cfi_s29ws256n(chip)) ||
	        hal_cfi_block(chip, addr, &start, &size) || !g_busy || start != g_erase.addr ||
	        g_suspended || g_outer || disk.span.chip)
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	uint32_t t0 = hal_stm_us(), elapsed;
	nor_operation_t op;
	op.result.offset = op.status_offset = start;
	uint32_t s = irq_mask();
	g_suspended = start;
	if (amd(chip))
		amd_suspend(&g_extended, &op);
	else
		intel_suspend(&g_extended, &op);
	irq_restore(s);
	if (amd(chip)) {
		while (hal_stm_us() - t0 < CFI_AMD_SUSPEND_US)
			;
		int r;
		do {
			elapsed = hal_stm_us() - t0;
			r = cfi_amd_poll(start, start, true);
		} while (r == 1 && elapsed <= SUSPEND_TIMEOUT_US);
		if (r == 1)
			return HAL_CFI_ERR_TIMEOUT;
		if (r || !amd_erase_paused(start)) {
			g_suspended = 0;
			if (r)
				g_busy = 0;
			/* Let the writer do the full sector verification outside this wait. */
			return r ? r : HAL_CFI_ERR_BUSY;
		}
	} else {
		uint16_t sr;
		do {
			elapsed = hal_stm_us() - t0;
			sr = get(start);
		} while (!(sr & HAL_CFI_SR_READY) && elapsed <= SUSPEND_TIMEOUT_US);
		if (!(sr & HAL_CFI_SR_READY))
			return HAL_CFI_ERR_TIMEOUT;
		if (!(sr & HAL_CFI_SR_ERASE_SUSPEND)) {
			g_suspended = 0;
			return finish(start, sr);
		}
		read_array(start);
	}
	g_erase.ran += hal_stm_us() - g_erase.since;
	g_outer = start;
	g_busy = 0;
	g_suspended = 0;
	return 1;
}

int hal_cfi_resume(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size) || start != g_erase.addr ||
	        (start != g_outer && start != g_suspended) || disk.span.chip)
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (g_stuck.state != STUCK_NONE) {
		/* A nested timeout cannot safely be followed by a resume or relock. */
		g_stuck.state = STUCK_RESET;
		return HAL_CFI_ERR_BUSY;
	}
	g_busy = 1;
	uint32_t s = irq_mask();
	nor_operation_t op;
	op.result.offset = op.status_offset = start;
	if (amd(chip))
		amd_resume(&g_extended, &op);
	else
		intel_resume(&g_extended, &op);
	g_outer = g_suspended = 0;
	irq_restore(s);
	if (amd(chip))
		await_status();
	g_erase.since = hal_stm_us();
	return 0;
}

HAL_RAMFUNC uint32_t cfi_suspended(void) {
	return g_suspended ? g_suspended : g_outer;
}

HAL_RAMFUNC uint32_t cfi_outer_erase(void) {
	return g_outer;
}

void hal_cfi_last_status(uint8_t *phase, uint16_t *sr, uint32_t *us) {
	*phase = g_last_phase;
	*sr = g_last_sr;
	*us = g_last_us;
}
