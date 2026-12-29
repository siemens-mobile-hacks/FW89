// SPDX-License-Identifier: MIT
/*
 * hal/cfi.h and hal/os.h for platform/flashmap on the host: a RAM flash with each board's chip
 * geometry (doc/hw/nor-flash.md), lock bits that start locked, and hal_panic as a longjmp.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/os.h>

#include "fake_cfi.h"
#include "instant_program.h"

uint8_t *fake_flash;
unsigned fake_erases, fake_programs, fake_unlocked_now, fake_blank_checks;
uint32_t fake_weak_block;
jmp_buf fake_panic_jmp;
char fake_panic_msg[256];

#define BLOCKS_MAX 600
static uint32_t lock_addr[BLOCKS_MAX];
static unsigned nlocks;

static struct hal_cfi_chip chips[2];
static unsigned nchips;

/* hal_cfi_eeprom_window()'s ranges, as hal/src/cfi/cfi.c keeps them. */
static struct {
	uint32_t start, size;
} eeprom[HAL_CFI_EEPROM_RANGES];

void hal_cfi_eeprom_window(unsigned i, uint32_t start, uint32_t size) {
	if (i < HAL_CFI_EEPROM_RANGES) {
		eeprom[i].start = start;
		eeprom[i].size = size;
	}
}

static uint32_t data_start, data_size;

int hal_cfi_data_open(uint32_t start) {
	const struct fw89_board *b = fw89_board();
	if (start && (start < b->apps_min || start > b->apps_max))
		return HAL_CFI_ERR_REFUSED;
	data_start = start;
	data_size = start ? b->data_start + b->data_size - start : 0;
	return 0;
}

static bool eeprom_in_block(uint32_t start, uint32_t size) {
	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++)
		if (eeprom[i].size && eeprom[i].start >= start && eeprom[i].start - start < size)
			return true;
	return false;
}

/* Read-while-write partitions of the chip being added (nor-flash.md, Summary); 0: none. */
static uint32_t next_part_size;
unsigned fake_cs0_parts = 1;

static void add_chip(uint32_t base, uint32_t size, const struct hal_cfi_region *r, unsigned n,
        uint16_t buffer, uint16_t cmdset) {
	struct hal_cfi_chip *c = &chips[nchips++];
	memset(c, 0, sizeof(*c));
	c->base = base;
	c->cmdset = cmdset;
	c->size = size;
	c->buffer_size = buffer;
	c->nregions = (uint8_t)n;
	memcpy(c->region, r, n * sizeof(*r));
	c->nparts = 1;
	c->part[0] = next_part_size ? (struct hal_cfi_region){0, size / next_part_size, next_part_size}
	                            : (struct hal_cfi_region){0, 1, size};
}

void fake_init(void) {
	if (!fake_flash)
		fake_flash = malloc(FW89_FLASH_SIZE);
	memset(fake_flash, 0xFF, FW89_FLASH_SIZE);
	fake_erases = fake_programs = fake_unlocked_now = fake_blank_checks = 0;
	fake_weak_block = 0;
	nlocks = 0;
	nchips = 0;
	data_start = data_size = 0;
#if (FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S68) && !defined(FAKE_INTEL_PAIR)
	static const struct hal_cfi_region r[] = {{0, 256, 0x40000}};
	next_part_size = fake_cs0_parts ? 0x800000u : 0;
	add_chip(0xA0000000u, 0x4000000u, r, 1, 1024, HAL_CFI_CMDSET_INTEL_PERF);
#else
	static const struct hal_cfi_region top[] = {{0, 255, 0x20000}, {0x1FE0000, 4, 0x8000}};
	static const struct hal_cfi_region bottom[] = {{0, 4, 0x8000}, {0x20000, 255, 0x20000}};
	next_part_size = fake_cs0_parts ? 0x200000u : 0;
	add_chip(0xA0000000u, 0x2000000u, top, 2, 64, HAL_CFI_CMDSET_INTEL_EXT);
	next_part_size = 0;
	add_chip(0xA2000000u, 0x2000000u, bottom, 2, 64, HAL_CFI_CMDSET_INTEL_EXT);
#endif
}

static uint8_t *at(uint32_t addr) {
	return fake_flash + (addr - FW89_FLASH_BASE);
}

static int unlocked(uint32_t start) {
	for (unsigned i = 0; i < nlocks; i++) {
		if (lock_addr[i] == start)
			return 1;
	}
	return 0;
}

int hal_cfi_probe(uint32_t query, struct hal_cfi_chip *chip) {
	for (unsigned i = 0; i < nchips; i++) {
		if (query >= chips[i].base && query - chips[i].base < chips[i].size) {
			*chip = chips[i];
			return 0;
		}
	}
	return HAL_CFI_ERR_NOCHIP;
}

int hal_cfi_block(const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size) {
	uint32_t off = addr - chip->base;

	for (unsigned i = 0; i < chip->nregions; i++) {
		const struct hal_cfi_region *r = &chip->region[i];
		if (off >= r->offset && off - r->offset < r->count * r->size) {
			*start = chip->base + r->offset + (off - r->offset) / r->size * r->size;
			*size = r->size;
			return 0;
		}
	}
	return HAL_CFI_ERR_PARAM;
}

/* Intel/ST blocks: 1 while locked; flashmap_protected() counts only AMD chips' sectors. */
int hal_cfi_clear_stock_dyb(const struct hal_cfi_chip *chip, uint32_t sector) {
	(void)chip;
	(void)sector;
	abort(); /* Intel/ST must never receive a DYB command. */
}

int hal_cfi_disk_dyb(const struct hal_cfi_chip *chip, uint32_t sector, bool protect) {
	(void)protect;
	return hal_cfi_clear_stock_dyb(chip, sector);
}

bool hal_cfi_has_dyb(const struct hal_cfi_chip *chip) {
	(void)chip;
	return false;
}

int hal_cfi_lock_state(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	return !unlocked(start);
}

int hal_cfi_unlock(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size) && !eeprom_in_block(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (!unlocked(start) && nlocks < BLOCKS_MAX)
		lock_addr[nlocks++] = start;
	fake_unlocked_now = nlocks;
	return 0;
}

int hal_cfi_lock(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size) && !eeprom_in_block(start, size))
		return HAL_CFI_ERR_REFUSED;
	for (unsigned i = 0; i < nlocks; i++) {
		if (lock_addr[i] == start) {
			lock_addr[i] = lock_addr[--nlocks];
			break;
		}
	}
	fake_unlocked_now = nlocks;
	return 0;
}

bool hal_cfi_writable(uint32_t addr, uint32_t len) {
	for (unsigned i = 0; i < HAL_CFI_EEPROM_RANGES; i++)
		if (eeprom[i].size && addr >= eeprom[i].start && len <= eeprom[i].size &&
		        addr - eeprom[i].start <= eeprom[i].size - len)
			return true;
	return addr >= data_start && len <= data_size && addr - data_start <= data_size - len;
}

int hal_cfi_partition(
        const struct hal_cfi_chip *chip, uint32_t addr, uint32_t *start, uint32_t *size) {
	uint32_t part = chip->part[0].size;

	if (addr < chip->base || addr - chip->base >= chip->size)
		return HAL_CFI_ERR_PARAM;
	*start = chip->base + (addr - chip->base) / part * part;
	*size = part;
	return 0;
}

int hal_cfi_program(const struct hal_cfi_chip *chip, uint32_t addr, const void *src, size_t len) {
	uint32_t start, size;
	if ((addr & 1) || (len & 1) || addr < chip->base || addr - chip->base + len > chip->size)
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(addr, (uint32_t)len))
		return HAL_CFI_ERR_REFUSED;
	if (hal_cfi_block(chip, addr, &start, &size) || addr + len > start + size)
		return HAL_CFI_ERR_PARAM;
	if (!unlocked(start))
		return HAL_CFI_ERR_LOCKED;
	const uint8_t *p = src;
	for (size_t i = 0; i < len; i++)
		at(addr)[i] &= p[i];
	fake_programs++;
	return memcmp(at(addr), src, len) ? HAL_CFI_ERR_VERIFY : 0;
}

int hal_cfi_program_word(const struct hal_cfi_chip *chip, uint32_t addr, uint16_t value) {
	uint8_t b[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
	return hal_cfi_program(chip, addr, b, 2);
}

int hal_cfi_erase_start(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (hal_cfi_block(chip, addr, &start, &size) || start != addr)
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	if (!unlocked(start))
		return HAL_CFI_ERR_LOCKED;
	memset(at(addr), 0xFF, size);
	fake_erases++;
	return 0;
}

/* An erase here ends at once: nothing is ever read beside it (intel/test_cfi_intel.c does that). */
int hal_cfi_poll(const struct hal_cfi_chip *chip, uint32_t addr) {
	(void)chip;
	(void)addr;
	return 0;
}

int hal_cfi_erase(const struct hal_cfi_chip *chip, uint32_t addr) {
	return hal_cfi_erase_start(chip, addr);
}

int hal_cfi_suspend(const struct hal_cfi_chip *chip, uint32_t addr) {
	(void)chip;
	(void)addr;
	return HAL_CFI_ERR_PARAM;
}

int hal_cfi_resume(const struct hal_cfi_chip *chip, uint32_t addr) {
	return hal_cfi_suspend(chip, addr);
}

/* The performance command set's blank check: an erase cut late (fake_weak_block) reads all FF
 * but fails it. */
int hal_cfi_blank_check(const struct hal_cfi_chip *chip, uint32_t addr) {
	uint32_t start, size;
	if (chip->cmdset != HAL_CFI_CMDSET_INTEL_PERF || hal_cfi_block(chip, addr, &start, &size))
		return HAL_CFI_ERR_PARAM;
	if (!hal_cfi_writable(start, size))
		return HAL_CFI_ERR_REFUSED;
	fake_blank_checks++;
	if (start == fake_weak_block)
		return 0;
	for (uint32_t i = 0; i < size; i++)
		if (at(start)[i] != 0xFF)
			return 0;
	return 1;
}

int hal_cfi_settle(void) {
	return 0;
}

_Noreturn void hal_panic(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(fake_panic_msg, sizeof(fake_panic_msg), fmt, ap);
	va_end(ap);
	longjmp(fake_panic_jmp, 1);
}

void hal_cfi_set_min_busy(uint32_t us) {
	(void)us;
}

uint64_t hal_time_us(void) {
	static uint64_t t;
	return t += 10;
}

uint32_t hal_stm_us(void) {
	return (uint32_t)hal_time_us();
}

void hal_msleep(uint32_t ms) {
	(void)ms;
}

void hal_sched_hold(bool on) {
	(void)on;
}

/* One thread: the lock only has to count. */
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
