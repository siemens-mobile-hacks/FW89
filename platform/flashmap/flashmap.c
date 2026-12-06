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
	for (unsigned i = 0; i < FW89_FLASH_REGION_COUNT; i++) {
		const struct fw89_board_region *r = &fw89_board_regions[i];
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
	uint32_t end = addr + len;

	if (len == 0 || end < addr || addr < FW89_FLASH_DATA_START ||
	        end > FW89_FLASH_DATA_START + FW89_FLASH_DATA_SIZE) {
		const char *name = flashmap_region_name(addr < FW89_FLASH_DATA_START ? addr : end - 1);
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

int flashmap_init(void) {
	const struct fw89_board_region *data = region_at(FW89_FLASH_DATA_START);
	uint32_t addr = FW89_FLASH_DATA_START, end = FW89_FLASH_DATA_START + FW89_FLASH_DATA_SIZE;
	uint32_t buffer = UINT32_MAX;

	if (!data || data->start != FW89_FLASH_DATA_START || data->size != FW89_FLASH_DATA_SIZE)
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
	for (addr = FW89_FLASH_DATA_START; addr < end; addr += FW89_FLASH_BLOCK) {
		const struct hal_cfi_chip *c = chip_at(addr);
		uint32_t a = addr, start, size;
		if (!c || c != chip_at(addr + FW89_FLASH_BLOCK - 1))
			return HAL_CFI_ERR_PARAM;
		while (a < addr + FW89_FLASH_BLOCK) {
			if (hal_cfi_block(c, a, &start, &size) || start != a)
				return HAL_CFI_ERR_PARAM;
			a += size;
		}
		if (a != addr + FW89_FLASH_BLOCK)
			return HAL_CFI_ERR_PARAM;
	}

	g_data = (struct flashmap_data){
	        .start = FW89_FLASH_DATA_START,
	        .size = FW89_FLASH_DATA_SIZE,
	        .block = FW89_FLASH_BLOCK,
	        .blocks = FW89_FLASH_DATA_SIZE / FW89_FLASH_BLOCK,
	        .buffer = buffer,
	};
	return 0;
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
