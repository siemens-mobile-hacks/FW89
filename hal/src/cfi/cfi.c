/* SPDX-License-Identifier: MIT */
/*
 * NOR driver (hal/cfi.h): the probe, the geometry and the Intel/ST command sets; the AMD command
 * set is cfi_amd.c's, every store hal_cfi_put()'s (cfi_bus.c). Command codes, status bits and the
 * CFI/PRI layout are in doc/hw/nor-flash.md, as is the stock firmware's way of writing: every
 * command group goes through the asynchronous alias CS4 with its write protection lifted for the
 * moment (facts 9-11), and buffered programs never cross a write-buffer boundary (fact 12).
 *
 * The file is .ramfunc, but for three functions, and is built with -mlong-calls, so the waits can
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

#define CMD_LOCK_CONFIRM 0x01
#define CMD_ERASE        0x20
#define CMD_WORD_EXT     0x40
#define CMD_WORD_PERF    0x41
#define CMD_CLEAR_STATUS 0x50
#define CMD_LOCK_SETUP   0x60
#define CMD_READ_STATUS  0x70
#define CMD_READ_ID      0x90
#define CMD_QUERY        0x98
#define CMD_SUSPEND      0xB0
#define CMD_BLANK_CHECK  0xBC
#define CMD_CONFIRM      0xD0
#define CMD_BUFFER_EXT   0xE8
#define CMD_BUFFER_PERF  0xE9
#define CMD_READ_ARRAY   0xFF
#define CMD_AMD_RESET    0xF0

#define QUERY_ADDR 0x555 /* word address of the CFI query command, as the stock's (fact 23) */
#define ID_LOCK    2    /* identifier word: block lock state */

/* Polls within a command sequence (write buffer available); each is one bus read. */
#define SEQ_POLLS 100000u

/* Floors for the timeouts, in case a CFI table gives zero. */
#define MIN_PROGRAM_TIMEOUT_US 10000u
#define MIN_ERASE_TIMEOUT_MS   10000u
/* The M58PR512LE's blank check takes 3.2 ms (typical; no maximum given, fact 38). */
#define BLANK_CHECK_TIMEOUT_US 100000u
#define SUSPEND_TIMEOUT_US     10000u

#define CHUNK_MAX 1024u

static uint32_t g_min_busy_us;
static volatile uint32_t g_busy_count;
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
	        {0xa2000000u, 0x0089, 0x881C, 0, HAL_CFI_CMDSET_INTEL_EXT},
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

/* The erase of hal_cfi_erase_start(): when it last started to run, how long it ran before that, and
 * its block from the suspend command until it runs again or has ended, for the crash writer. */
static struct {
	uint32_t since, ran;
	volatile uint32_t suspended;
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
	if (sr & HAL_CFI_SR_REGION_ERR)
		return HAL_CFI_ERR_REGION;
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


HAL_RAMFUNC uint32_t hal_cfi_busy_count(void) {
	return g_busy_count;
}

HAL_RAMFUNC int hal_cfi_busy(void) {
	return g_busy;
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
	if (g_stuck.state == STUCK_RESET)
		return HAL_CFI_ERR_BUSY;
	if (g_stuck.amd) {
		if (cfi_amd_poll(g_stuck.sector, g_stuck.addr, g_stuck.erase) == 1)
			return HAL_CFI_ERR_BUSY;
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
	finish(g_stuck.addr, sr);
	return 0;
}

HAL_RAMFUNC static void busy_begin(void) {
	g_busy = 1;
	g_busy_count++;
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

HAL_RAMFUNC static int read_query(uint32_t q, struct hal_cfi_chip *chip) {
	if (query_byte(q, 0x10) != 'Q' || query_byte(q, 0x11) != 'R' || query_byte(q, 0x12) != 'Y')
		return HAL_CFI_ERR_NOCHIP;
	chip->cmdset = (uint16_t)query_le(q, 0x13, 2);
	if (chip->cmdset != HAL_CFI_CMDSET_INTEL_EXT && chip->cmdset != HAL_CFI_CMDSET_INTEL_PERF &&
	        chip->cmdset != HAL_CFI_CMDSET_AMD)
		return HAL_CFI_ERR_NOCHIP;
	uint32_t pri = query_le(q, 0x15, 2);

	chip->word_us = 1u << query_byte(q, 0x1F);
	chip->buffer_us = 1u << query_byte(q, 0x20);
	chip->erase_ms = 1u << query_byte(q, 0x21);
	chip->word_max_us = chip->word_us << query_byte(q, 0x23);
	chip->buffer_max_us = chip->buffer_us << query_byte(q, 0x24);
	chip->erase_max_ms = chip->erase_ms << query_byte(q, 0x25);
	uint32_t size_log2 = query_byte(q, 0x27);
	uint32_t buf_log2 = query_le(q, 0x2A, 2);
	if (size_log2 > 28 || buf_log2 < 1 || buf_log2 > 10)
		return HAL_CFI_ERR_NOCHIP;
	chip->size = 1u << size_log2;
	chip->buffer_size = (uint16_t)(1u << buf_log2);

	uint32_t nregions = query_byte(q, 0x2C);
	uint32_t offset = 0;
	if (nregions == 0 || nregions > HAL_CFI_MAX_REGIONS)
		return HAL_CFI_ERR_NOCHIP;
	chip->nregions = (uint8_t)nregions;
	for (uint32_t r = 0; r < nregions; r++) {
		uint32_t count = query_le(q, 0x2D + r * 4, 2) + 1;
		uint32_t size = query_le(q, 0x2F + r * 4, 2) * 256;
		chip->region[r] = (struct hal_cfi_region){offset, count, size};
		offset += count * size;
	}
	if (offset != chip->size)
		return HAL_CFI_ERR_NOCHIP;

	if (query_byte(q, pri) != 'P' || query_byte(q, pri + 1) != 'R' || query_byte(q, pri + 2) != 'I')
		return HAL_CFI_ERR_NOCHIP;
	bool v14 = query_byte(q, pri + 4) >= '4';
	chip->nparts = 0;
	if (chip->cmdset == HAL_CFI_CMDSET_AMD) {
		if (v14)
			parse_banks(q, pri, chip);
		return whole_chip_unless_covered(chip);
	}
	chip->features = query_le(q, pri + 5, 4);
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
	int ret = read_query(query, chip);
	if (ret == 0 && amd(chip)) {
		cfi_set_amd(query);
		put(query, CMD_AMD_RESET);
		irq_restore(s);
		uint64_t id = cfi_amd_id(query);
		chip->vendor = (uint16_t)(id >> 32);
		chip->device = (uint16_t)(id >> 16);
		chip->device2 = (uint16_t)id;
	} else {
		put(query, CMD_READ_ID);
		chip->vendor = get(query);
		chip->device = get(query + 2);
		put(query, CMD_READ_ARRAY);
		irq_restore(s);
	}

	if (ret == 0)
		chip->base = query & ~(chip->size - 1);
	return ret;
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

HAL_RAMFUNC static int lock_command(
        const struct hal_cfi_chip *chip, uint32_t addr, uint16_t confirm) {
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
		return confirm == CMD_CONFIRM && cfi_amd_protected(start) ? HAL_CFI_ERR_LOCKED : 0;
	busy_begin();
	uint32_t s = irq_mask();
	put(start, CMD_CLEAR_STATUS);
	put(start, CMD_LOCK_SETUP);
	put(start, confirm);
	put(start, CMD_READ_STATUS);
	irq_restore(s);
	return finish(start, wait_ready(start, hal_stm_us(), MIN_PROGRAM_TIMEOUT_US, false));
}

HAL_RAMFUNC int hal_cfi_unlock(const struct hal_cfi_chip *chip, uint32_t addr) {
	return lock_command(chip, addr, CMD_CONFIRM);
}

HAL_RAMFUNC int hal_cfi_lock(const struct hal_cfi_chip *chip, uint32_t addr) {
	return lock_command(chip, addr, CMD_LOCK_CONFIRM);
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

/* An AMD program or erase started at sector: waits for it and ends the busy state. */
HAL_RAMFUNC static int amd_finish(const struct hal_cfi_chip *chip, uint32_t sector, uint32_t addr,
        bool erase) {
	int err = cfi_amd_wait(sector, addr, hal_stm_us(),
	        erase ? erase_timeout_us(chip) : program_timeout(chip), g_min_busy_us, erase, erase);

	if (err == HAL_CFI_ERR_TIMEOUT)
		return amd_stuck(sector, addr, erase);
	g_busy = 0;
	return err;
}

HAL_RAMFUNC int hal_cfi_program_word(
        const struct hal_cfi_chip *chip, uint32_t addr, uint16_t value) {
	uint32_t start, size;

	if ((addr & 1) || !in_chip(chip, addr, 2) || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(addr, 2))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	int err;
	busy_begin();
	if (amd(chip)) {
		cfi_amd_program_word_start(start, addr, value);
		err = amd_finish(chip, start, addr, false);
	} else {
		uint16_t cmd = chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF ? CMD_WORD_PERF : CMD_WORD_EXT;
		uint32_t s = irq_mask();
		put(addr, CMD_CLEAR_STATUS);
		put(addr, cmd);
		put(addr, value);
		irq_restore(s);
		uint32_t t0 = hal_stm_us();
		g_last_phase = HAL_CFI_PHASE_WORD;
		err = finish(addr, wait_ready(addr, t0, program_timeout(chip), false));
	}
	if (err == 0 && (get(addr) & value) != get(addr))
		err = HAL_CFI_ERR_VERIFY;
	return err;
}

HAL_RAMFUNC static int verify(uint32_t addr, const uint8_t *src, uint32_t words) {
	for (uint32_t i = 0; i < words; i++) {
		if (get(addr + i * 2) != (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8)))
			return HAL_CFI_ERR_VERIFY;
	}
	return 0;
}

/* The buffered program's command, once the chip has a buffer free. */
HAL_RAMFUNC static bool load_begin(const struct hal_cfi_chip *chip, uint32_t addr, uint32_t words) {
	uint16_t cmd = chip->cmdset == HAL_CFI_CMDSET_INTEL_PERF ? CMD_BUFFER_PERF : CMD_BUFFER_EXT;
	uint16_t sr = 0;

	put(addr, CMD_CLEAR_STATUS);
	put(addr, cmd);
	g_last_phase = HAL_CFI_PHASE_BUFFER_SETUP;
	for (uint32_t n = 0; n < SEQ_POLLS; n++) {
		sr = get(addr);
		if (sr & HAL_CFI_SR_READY)
			break;
	}
	g_last_sr = sr;
	g_last_us = 0;
	if (sr & HAL_CFI_SR_READY)
		put(addr, (uint16_t)(words - 1));
	return sr & HAL_CFI_SR_READY;
}

/* How often a load looks for a waiting interrupt, and how few words left are finished first: the
 * stock's numbers (doc/hw/nor-flash.md fact 39). FW89's own: after so many restarts it goes on. */
#define LOAD_LOOK     32u
#define LOAD_FINISH   8u
#define LOAD_RESTARTS 8u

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
#ifdef FW89_RAMBOOT
	return hal_cfi_writable(other, 2) ? other : 0;
#else
	return other >= data_start && other - data_start < data_size ? other : 0;
#endif
#endif
}

/*
 * Loads and confirms one buffered program with IRQ masked. An interrupt that waits ends the load
 * as the stock ends it: a write to another block, which the chip takes as an abort without
 * programming anything; then the load starts again. False when the chip gives no buffer.
 */
HAL_RAMFUNC static bool load_buffer(
        const struct hal_cfi_chip *chip, uint32_t addr, const uint8_t *src, uint32_t words) {
	uint32_t other = abort_address(addr), restarts = 0;
	uint32_t s = irq_mask(), since = cfi_time_us();

	bool ready = load_begin(chip, addr, words);
	for (uint32_t i = 0; ready && i < words;) {
		put(addr + i * 2, (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8)));
		i++;
		if (!other || i % LOAD_LOOK || i + LOAD_FINISH > words || restarts >= LOAD_RESTARTS ||
		        !cfi_irq_waiting(s))
			continue;
		put(other, CMD_READ_ARRAY);
		put(addr, CMD_CLEAR_STATUS);
		put(addr, CMD_READ_ARRAY);
		load_unmask(s, since);
		restarts++;
		g_load_restarts++;
		s = irq_mask();
		since = cfi_time_us();
		ready = load_begin(chip, addr, words);
		i = 0;
	}
	if (ready) {
		put(addr, CMD_CONFIRM);
	} else {
		g_stuck.state = STUCK_RESET;
	}
	load_unmask(s, since);
	return ready;
}

/* One buffered program; [addr, addr + len) lies in one write buffer. */
HAL_RAMFUNC static int program_chunk(
        const struct hal_cfi_chip *chip, uint32_t addr, const uint8_t *src, uint32_t len) {
	uint32_t words = len / 2;

	/* Empty SMS.dat slots and other FF padding can fill whole buffers.
	 * Only omit a program if every word already has the requested value. */
	if (!verify(addr, src, words))
		return 0;

	busy_begin();
	if (amd(chip)) {
		uint32_t start, size;
		hal_cfi_block(chip, addr, &start, &size);
		cfi_amd_program_buffer_start(start, addr, src, words);
		int err = amd_finish(chip, start, addr + len - 2, false);
		return err ? err : verify(addr, src, words);
	}
	if (!load_buffer(chip, addr, src, words))
		return HAL_CFI_ERR_TIMEOUT;

	g_last_phase = HAL_CFI_PHASE_BUFFER;
	int err = finish(addr, wait_ready(addr, hal_stm_us(), program_timeout(chip), false));
	return err ? err : verify(addr, src, words);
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

HAL_RAMFUNC static int program_words(
        const struct hal_cfi_chip *chip, uint32_t addr, const uint8_t *src, uint32_t words) {
	for (uint32_t i = 0; i < words; i++) {
		uint16_t v = (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8));
		if (get(addr + i * 2) == v)
			continue;
		int err = hal_cfi_program_word(chip, addr + i * 2, v);
		if (err)
			return err;
	}
	return verify(addr, src, words);
}

HAL_RAMFUNC int hal_cfi_program(
        const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len) {
	const uint8_t *p = src;

	if ((addr & 1) || (len & 1) || !in_chip(chip, addr, len))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(addr, (uint32_t)len))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	while (len) {
		uint32_t room = chip->buffer_size - (addr & (chip->buffer_size - 1u));
		uint32_t n = len < room ? (uint32_t)len : room;
		if (n > CHUNK_MAX)
			n = CHUNK_MAX;
		int err = !amd(chip) && holds_data(addr, n / 2) ? program_words(chip, addr, p, n / 2)
		                                                : program_chunk(chip, addr, p, n);
		if (err)
			return err;
		addr += n;
		p += n;
		len -= n;
	}
	return 0;
}

HAL_RAMFUNC int hal_cfi_erase_start(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	busy_begin();
	g_erase.ran = 0;
	g_erase.suspended = 0;
	if (amd(chip)) {
		cfi_amd_erase_start(start);
		g_erase.since = hal_stm_us();
		return 0;
	}
	uint32_t s = irq_mask();
	put(start, CMD_CLEAR_STATUS);
	put(start, CMD_ERASE);
	put(start, CMD_CONFIRM);
	irq_restore(s);
	g_erase.since = hal_stm_us();
	return 0;
}

/* An AMD chip ignores an erase of a protected sector: the sector must read erased afterwards. */
HAL_RAMFUNC static int erased(uint32_t start, uint32_t size) {
	for (uint32_t off = 0; off < size; off += 2) {
		if (get(start + off) != 0xFFFF)
			return HAL_CFI_ERR_VERIFY;
	}
	return 0;
}

int hal_cfi_poll(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	/* The time comes before the look, as in wait_ready(). */
	uint32_t ran = g_erase.ran + (hal_stm_us() - g_erase.since);
	bool late = ran > erase_timeout_us(chip) + g_min_busy_us;
	if (ran < g_min_busy_us)
		return 1;
	if (amd(chip)) {
		int r = cfi_amd_poll(start, start, true);
		if (r == 1 && late)
			return amd_stuck(start, start, true);
		if (r != 1)
			g_busy = 0;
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
	g_erase.suspended = 0;
	return finish(start, sr);
}

HAL_RAMFUNC int hal_cfi_erase(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	int err = hal_cfi_erase_start(chip, addr);

	if (err)
		return err;
	hal_cfi_block(chip, addr, &start, &size);
	if (amd(chip)) {
		err = amd_finish(chip, start, start, true);
		return err ? err : erased(start, size);
	}
	uint32_t t0 = hal_stm_us();
	return finish(start, wait_ready(start, t0, erase_timeout_us(chip), true));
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
	put(start, CMD_CLEAR_STATUS);
	put(start, CMD_BLANK_CHECK);
	put(start, CMD_CONFIRM);
	irq_restore(s);
	int err = finish(start, wait_ready(start, hal_stm_us(), BLANK_CHECK_TIMEOUT_US, false));
	if (err == HAL_CFI_ERR_ERASE)
		return 0;
	return err ? err : 1;
}

/* AMD chips: not supported. */
int hal_cfi_suspend(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (amd(chip) || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	uint32_t t0 = hal_stm_us(), elapsed;
	uint16_t sr;
	uint32_t s = irq_mask();
	g_erase.suspended = start;
	put(start, CMD_SUSPEND);
	put(start, CMD_READ_STATUS);
	irq_restore(s);
	do {
		elapsed = hal_stm_us() - t0;
		sr = get(start);
	} while (!(sr & HAL_CFI_SR_READY) && elapsed <= SUSPEND_TIMEOUT_US);
	if (!(sr & HAL_CFI_SR_READY))
		return HAL_CFI_ERR_TIMEOUT;
	if (sr & HAL_CFI_SR_ERASE_SUSPEND) {
		g_erase.ran += hal_stm_us() - g_erase.since;
		read_array(start);
		return 1;
	}
	g_erase.suspended = 0;
	return finish(start, sr);
}

int hal_cfi_resume(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;

	if (amd(chip) || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	g_busy = 1;
	uint32_t s = irq_mask();
	put(start, CMD_CONFIRM);
	put(start, CMD_READ_STATUS);
	g_erase.suspended = 0;
	irq_restore(s);
	g_erase.since = hal_stm_us();
	return 0;
}

HAL_RAMFUNC uint32_t cfi_suspended(void) {
	return g_erase.suspended;
}

void hal_cfi_last_status(uint8_t *phase, uint16_t *sr, uint32_t *us) {
	*phase = g_last_phase;
	*sr = g_last_sr;
	*us = g_last_us;
}
