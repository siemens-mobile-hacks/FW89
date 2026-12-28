/* SPDX-License-Identifier: MIT */
/*
 * The AMD command set (CFI 0x0002; the Spansion S29WS256N, 0001:227E:2230, of the owner's S75 and of some CF75s):
 * autoselect, write-buffer and word program, sector erase, the DQ6 toggle and DQ5 time-out wait.
 * Facts and sources: doc/hw/nor-flash.md facts 27-36. Every cycle goes through
 * hal_cfi_put(), and every cycle of a program or erase lands in the sector it works on: the unlock
 * cycles at the sector's start + 0xAAA and + 0x554 (the chip decodes only their low address
 * bits). The only protection changes are to one sector's volatile DYB on the S75, C81 and CF75:
 * cleared for the FFS and FW89's own disk at mount, and cleared and set again around a write to the
 * apps area or to EXIT, the crash log (doc/hw/s75-flash-boot.md, doc/hw/sgold-flash.md).
 *
 * No function here stores a halfword (tools/ramboot/check_flash_writes.py): a flash cycle is a
 * halfword store, and the only one is hal_cfi_put()'s.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>
#include <hal/stm.h>

#include "cfi-internal.h"

#define CMD_UNLOCK1      0xAA
#define CMD_UNLOCK2      0x55
#define CMD_PROGRAM      0xA0
#define CMD_BUFFER_LOAD  0x25
#define CMD_BUFFER_WRITE 0x29
#define CMD_ERASE_SETUP  0x80
#define CMD_SECTOR_ERASE 0x30
#define CMD_AUTOSELECT   0x90
#define CMD_QUERY        0x98
#define CMD_RESET        0xF0
#define CMD_READ_ARRAY   0xFF

#define DYB_SET   0
#define DYB_CLEAR 1

#define ADDR_UNLOCK1 (0x555u * 2)
#define ADDR_UNLOCK2 (0x2AAu * 2)

#define AUTOSELECT_MANUFACTURER 0x00
#define AUTOSELECT_DEVICE1      0x01
#define AUTOSELECT_PROTECTION   0x02
#define AUTOSELECT_DEVICE2      0x0E

/* From the last cycle of a buffer program or a sector erase to the first look at the status, as the
 * stock waits (doc/hw/nor-flash.md fact 33): one before the chip shows it would pass for the end. */
#define STATUS_US 4u

/* The longest write-buffer load cfi_amd_allowed() takes (the S29WS256N's is 32 words). */
#define BUFFER_WORDS_MAX 512u

enum guard_state {
	IDLE,
	UNLOCK1,
	UNLOCK2,
	PROGRAM_DATA,
	BUFFER_COUNT,
	BUFFER_LOAD,
	BUFFER_CONFIRM,
	ERASE1,
	ERASE2,
	ERASE3,
};

struct guard {
	uint8_t state;
	uint32_t left; /* write-buffer words still to load */
};

static struct guard g_guard[2];

/* Only the validated sector may enter this sequence. Keep the target and the step in RAM:
 * the board descriptor is in flash and cannot be consulted in DYB mode. */
static volatile uint32_t g_dyb_sector;
static unsigned g_dyb_step;
static uint32_t g_dyb_value;

HAL_RAMFUNC __attribute__((noinline)) bool cfi_amd_dyb_allowed(uint32_t addr, uint16_t value) {
	uint32_t sector = g_dyb_sector;
	switch (g_dyb_step++) {
		case 0:
			return addr == sector + ADDR_UNLOCK1 && value == CMD_UNLOCK1;
		case 1:
			return addr == sector + ADDR_UNLOCK2 && value == CMD_UNLOCK2;
		case 2:
			return addr == sector + ADDR_UNLOCK1 && value == 0xE0;
		case 3:
			return addr == sector && value == CMD_PROGRAM;
		case 4:
			return addr == sector && value == g_dyb_value;
		case 5:
			return addr == sector && value == 0x90;
		case 6:
			return addr == sector && value == 0;
		default:
			return false;
	}
}

#ifdef CFI_RECOVERS
HAL_RAMFUNC unsigned cfi_recover_dyb(uint32_t *sector, uint16_t *value) {
	unsigned step = g_dyb_sector ? g_dyb_step : 0;

	*sector = g_dyb_sector;
	*value = (uint16_t)g_dyb_value;
	g_dyb_sector = 0;
	g_guard[0].state = g_guard[1].state = IDLE;
	return step;
}
#endif

/*
 * The cycles a program, an erase or a read-only mode needs, and nothing else. Reset (F0), CFI
 * query (98) and read array (FF) may go anywhere at any time, as may the two unlock cycles; after
 * them only autoselect (90), reset, word program (A0), write-buffer load (25) and erase setup (80).
 * A program's data, a write-buffer load with its count, words and confirm (29), and the sector
 * erase (30) must lie in hal_cfi_writable(). Outside the separate DYB sequence, DYB entry is
 * refused. PPB, PPB lock, lock register, password, Secured Silicon and configuration-register
 * commands, unlock bypass, chip erase (10) and suspend/resume are refused.
 */
HAL_RAMFUNC bool cfi_amd_allowed(unsigned window, uint32_t addr, uint16_t value) {
	struct guard *g = &g_guard[window & 1];
	bool writable = hal_cfi_writable(addr, 2);

	if (g_dyb_sector)
		return writable && g->state == IDLE && cfi_amd_dyb_allowed(addr, value);
	switch (g->state) {
		case PROGRAM_DATA:
			g->state = IDLE;
			return writable;
		case BUFFER_COUNT:
			if (!writable || value >= BUFFER_WORDS_MAX) {
				g->state = IDLE;
				return false;
			}
			g->left = value + 1u;
			g->state = BUFFER_LOAD;
			return true;
		case BUFFER_LOAD:
			if (!writable) {
				g->state = IDLE;
				return false;
			}
			if (--g->left == 0)
				g->state = BUFFER_CONFIRM;
			return true;
		case BUFFER_CONFIRM:
			g->state = IDLE;
			return writable && value == CMD_BUFFER_WRITE;
		default:
			break;
	}
	if (value == CMD_RESET || value == CMD_QUERY || value == CMD_READ_ARRAY) {
		g->state = IDLE;
		return true;
	}
	switch (g->state) {
		case IDLE:
			if (value == CMD_UNLOCK1) {
				g->state = UNLOCK1;
				return true;
			}
			return false;
		case UNLOCK1:
			g->state = value == CMD_UNLOCK2 ? UNLOCK2 : IDLE;
			return value == CMD_UNLOCK2;
		case UNLOCK2:
			g->state = IDLE;
			if (value == CMD_AUTOSELECT)
				return true;
			if (value == CMD_PROGRAM && writable)
				g->state = PROGRAM_DATA;
			else if (value == CMD_BUFFER_LOAD && writable)
				g->state = BUFFER_COUNT;
			else if (value == CMD_ERASE_SETUP && writable)
				g->state = ERASE1;
			return g->state != IDLE;
		case ERASE1:
			g->state = value == CMD_UNLOCK1 ? ERASE2 : IDLE;
			return value == CMD_UNLOCK1;
		case ERASE2:
			g->state = value == CMD_UNLOCK2 ? ERASE3 : IDLE;
			return value == CMD_UNLOCK2;
		case ERASE3:
			g->state = IDLE;
			return value == CMD_SECTOR_ERASE && writable;
		default:
			g->state = IDLE;
			return false;
	}
}

static HAL_ALWAYS_INLINE void unlock(uint32_t base) {
	hal_cfi_put(base + ADDR_UNLOCK1, CMD_UNLOCK1);
	hal_cfi_put(base + ADDR_UNLOCK2, CMD_UNLOCK2);
}

/* A whole writable sector of a Spansion part FW89 writes; its size, or 0. */
static HAL_ALWAYS_INLINE uint32_t dyb_sector(const struct hal_cfi_chip *chip, uint32_t sector) {
	uint32_t start, size;
	if (!cfi_amd_known(chip) || hal_cfi_block(chip, sector, &start, &size) || start != sector || size <= ADDR_UNLOCK1 ||
	        !hal_cfi_writable(start, size))
		return 0;
	return size;
}

/* Inlined, so that check_flash_writes.py sees each caller check its scope before the cycles. */
static HAL_ALWAYS_INLINE void write_dyb(uint32_t sector, uint16_t value) {
	uint32_t s = cfi_irq_mask();
	g_dyb_step = 0;
	g_dyb_value = value;
	g_dyb_sector = sector;
	unlock(sector);
	hal_cfi_put(sector + ADDR_UNLOCK1, 0xE0);
	hal_cfi_put(sector, CMD_PROGRAM);
	hal_cfi_put(sector, value);
	hal_cfi_put(sector, 0x90);
	hal_cfi_put(sector, 0);
	g_dyb_sector = 0;
	cfi_irq_restore(s);
}

#if !defined(CFI_S66) || !defined(FW89_UPDATER)
HAL_RAMFUNC __attribute__((noinline)) bool cfi_amd_stock_sector(
        const struct hal_cfi_chip *chip, uint32_t sector) {
	uint32_t start = sector, size = dyb_sector(chip, sector);
	if (!size)
		return false;
#ifdef CFI_S66
	return hal_cfi_s66_ffs(start, size);
#else
	const struct fw89_board *b = fw89_board();
	for (unsigned i = 0; i < b->stock_ffs_count; i++) {
		const struct fw89_board_stock_ffs *v = &b->stock_ffs[i];
		if (start >= v->start && size <= v->size && start - v->start <= v->size - size)
			return true;
	}
	return false;
#endif
}

HAL_RAMFUNC int hal_cfi_clear_stock_dyb(const struct hal_cfi_chip *chip, uint32_t sector) {
	if (!cfi_amd_stock_sector(chip, sector))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	write_dyb(sector, DYB_CLEAR);
	return cfi_amd_protected(sector) ? HAL_CFI_ERR_LOCKED : 0;
}
#endif

bool hal_cfi_has_dyb(const struct hal_cfi_chip *chip) {
	return cfi_amd_known(chip);
}

#if HAL_CFI_DYB && !defined(FW89_RAMBOOT) && !defined(FW89_UPDATER) && !defined(CFI_S66)
HAL_RAMFUNC __attribute__((noinline)) bool cfi_amd_disk_sector(
        const struct hal_cfi_chip *chip, uint32_t sector) {
	uint32_t size = dyb_sector(chip, sector);
	return size && cfi_disk_opened(sector, size);
}

HAL_RAMFUNC int hal_cfi_disk_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect) {
	if (!cfi_amd_disk_sector(chip, sector))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	write_dyb(sector, protect ? DYB_SET : DYB_CLEAR);
	return cfi_amd_protected(sector) == protect ? 0 : HAL_CFI_ERR_LOCKED;
}
#endif

#if !defined(FW89_RAMBOOT) && HAL_CFI_DYB
HAL_RAMFUNC __attribute__((noinline)) bool cfi_amd_apps_sector(
        const struct hal_cfi_chip *chip, uint32_t sector) {
	uint32_t size = dyb_sector(chip, sector);
	return size && cfi_apps_opened(sector, size);
}

HAL_RAMFUNC int hal_cfi_apps_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect) {
	if (!cfi_amd_apps_sector(chip, sector))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	write_dyb(sector, protect ? DYB_SET : DYB_CLEAR);
	return cfi_amd_protected(sector) == protect ? 0 : HAL_CFI_ERR_LOCKED;
}

#ifndef FW89_UPDATER
HAL_RAMFUNC __attribute__((noinline)) bool cfi_amd_exit_sector(
        const struct hal_cfi_chip *chip, uint32_t sector) {
	uint32_t size = dyb_sector(chip, sector);
	return size && cfi_exit_opened(sector, size);
}

HAL_RAMFUNC int cfi_exit_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect) {
	if (!cfi_amd_exit_sector(chip, sector))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_settle())
		return HAL_CFI_ERR_BUSY;
	write_dyb(sector, protect ? DYB_SET : DYB_CLEAR);
	return cfi_amd_protected(sector) == protect ? 0 : HAL_CFI_ERR_LOCKED;
}
#endif
#endif

HAL_RAMFUNC uint64_t cfi_amd_id(uint32_t q) {
	uint32_t s = cfi_irq_mask();

	unlock(q);
	hal_cfi_put(q + ADDR_UNLOCK1, CMD_AUTOSELECT);
	uint64_t id = (uint64_t)cfi_get(q + AUTOSELECT_MANUFACTURER * 2) << 32 |
	              (uint32_t)cfi_get(q + AUTOSELECT_DEVICE1 * 2) << 16 |
	              cfi_get(q + AUTOSELECT_DEVICE2 * 2);
	hal_cfi_put(q, CMD_RESET);
	cfi_irq_restore(s);
	return id;
}

HAL_RAMFUNC int cfi_amd_protected(uint32_t sector) {
	uint32_t s = cfi_irq_mask();

	unlock(sector);
	hal_cfi_put(sector + ADDR_UNLOCK1, CMD_AUTOSELECT);
	int protected = cfi_get(sector + AUTOSELECT_PROTECTION * 2) & 1;
	hal_cfi_put(sector, CMD_RESET);
	cfi_irq_restore(s);
	return protected;
}

HAL_RAMFUNC void cfi_amd_program_word_start(uint32_t sector, uint32_t addr, uint16_t value) {
	uint32_t s = cfi_irq_mask();

	unlock(sector);
	hal_cfi_put(sector + ADDR_UNLOCK1, CMD_PROGRAM);
	hal_cfi_put(addr, value);
	cfi_irq_restore(s);
}

HAL_RAMFUNC static void await_status(void) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start < STATUS_US)
		;
}

HAL_RAMFUNC void cfi_amd_program_buffer_start(
        uint32_t sector, uint32_t addr, const uint8_t *src, uint32_t words) {
	uint32_t s = cfi_irq_mask();

	unlock(sector);
	hal_cfi_put(addr, CMD_BUFFER_LOAD);
	hal_cfi_put(addr, (uint16_t)(words - 1));
	for (uint32_t i = 0; i < words; i++)
		hal_cfi_put(addr + i * 2, (uint16_t)(src[2 * i] | (src[2 * i + 1] << 8)));
	hal_cfi_put(sector, CMD_BUFFER_WRITE);
	cfi_irq_restore(s);
	await_status();
}

HAL_RAMFUNC void cfi_amd_erase_start(uint32_t sector) {
	uint32_t s = cfi_irq_mask();

	unlock(sector);
	hal_cfi_put(sector + ADDR_UNLOCK1, CMD_ERASE_SETUP);
	unlock(sector);
	hal_cfi_put(sector, CMD_SECTOR_ERASE);
	cfi_irq_restore(s);
	await_status();
}

static HAL_ALWAYS_INLINE bool toggling(uint32_t addr, uint16_t *status) {
	/* Any read in the bank turns DQ6: one by an interrupt in between would look like the end. */
	uint32_t s = cfi_irq_mask();
	uint16_t first = cfi_get(addr);

	*status = cfi_get(addr);
	cfi_irq_restore(s);
	return ((first ^ *status) & CFI_AMD_DQ6) != 0;
}

/* After a failed operation: the write-to-buffer-abort reset after an abort, else reset. */
HAL_RAMFUNC static int cfi_amd_fail(uint32_t sector, uint32_t addr, int err) {
	uint32_t s = cfi_irq_mask();

	if (err == HAL_CFI_ERR_SEQUENCE)
		unlock(sector);
	hal_cfi_put(err == HAL_CFI_ERR_SEQUENCE ? sector + ADDR_UNLOCK1 : addr, CMD_RESET);
	cfi_irq_restore(s);
	return err;
}

/* 0 when done, 1 while busy, or the failure, from one toggle look (two reads, and two more to
 * confirm an error bit). */
HAL_RAMFUNC static int cfi_amd_look(uint32_t addr, bool erase) {
	uint16_t status;

	if (!toggling(addr, &status))
		return 0;
	if (status & (CFI_AMD_DQ5 | CFI_AMD_DQ1)) {
		bool aborted = !erase && (status & CFI_AMD_DQ1);
		if (!toggling(addr, &status))
			return 0;
		if (aborted)
			return HAL_CFI_ERR_SEQUENCE;
		if (status & CFI_AMD_DQ5)
			return erase ? HAL_CFI_ERR_ERASE : HAL_CFI_ERR_PROGRAM;
	}
	return 1;
}

HAL_RAMFUNC int cfi_amd_poll(uint32_t sector, uint32_t addr, bool erase) {
	int r = cfi_amd_look(addr, erase);

	return r < 0 ? cfi_amd_fail(sector, addr, r) : r;
}

HAL_RAMFUNC int cfi_amd_wait(uint32_t sector, uint32_t addr, uint32_t start, uint32_t timeout_us,
        uint32_t min_busy_us, bool erase, bool sleep) {
	/* The time comes before each look: a thread held off past the deadline looks once more. */
	for (;;) {
		uint32_t elapsed = hal_stm_us() - start;
		int r = cfi_amd_look(addr, erase);
		if (r < 0)
			return cfi_amd_fail(sector, addr, r);
		if (r == 0 && elapsed >= min_busy_us)
			return 0;
		if (r && elapsed > timeout_us + min_busy_us)
			return HAL_CFI_ERR_TIMEOUT;
		if (sleep && elapsed > 2000)
			hal_msleep(1);
	}
}
