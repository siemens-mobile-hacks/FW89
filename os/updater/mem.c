/* SPDX-License-Identifier: MIT */
/* The updater's page table, caches and the C library's memory functions. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/os.h>

#include "mem.h"

#define MIB        0x100000u
#define SECTION    0x412u /* privileged read and write, domain 0 */
#define CACHED     0x00Cu /* write-back */
#define SCTLR_M    (1u << 0)
#define SCTLR_C    (1u << 2)
#define SCTLR_I    (1u << 12)
#define SCTLR_V    (1u << 13)

static uint32_t table[4096] __attribute__((aligned(16384), section(".table")));

void mmu_start(void) {
	uint32_t sctlr;

	for (uint32_t i = 0; i < 4096; i++)
		table[i] = i * MIB | SECTION;
	table[0] |= CACHED;
	for (uint32_t a = SDRAM_START; a < SDRAM_START + SDRAM_SIZE; a += MIB)
		table[a / MIB] |= CACHED;
	for (uint32_t i = 0; i < FLASH_BYTES / MIB; i++)
		table[FLASH_CACHED / MIB + i] = (FW89_FLASH_BASE + i * MIB) | SECTION | CACHED;
	table[VECTORS_VA / MIB] = (VECTORS_PA & ~(MIB - 1)) | SECTION;

	__asm__ volatile("mcr p15, 0, %1, c7, c10, 4\n"
	                 "mcr p15, 0, %1, c7, c7, 0\n"
	                 "mcr p15, 0, %1, c8, c7, 0\n"
	                 "mcr p15, 0, %2, c2, c0, 0\n"
	                 "mcr p15, 0, %3, c3, c0, 0\n"
	                 "mrc p15, 0, %0, c1, c0, 0\n"
	                 "orr %0, %0, %4\n"
	                 "mcr p15, 0, %0, c1, c0, 0\n"
	                 "nop\n"
	                 "nop\n"
	                 : "=&r"(sctlr)
	                 : "r"(0), "r"(table), "r"(1), "r"(SCTLR_M | SCTLR_C | SCTLR_I | SCTLR_V)
	                 : "memory");
}

static uint32_t line_of(const void *p) {
	return (uint32_t)(uintptr_t)p & ~(HAL_DCACHE_LINE - 1u);
}

void hal_dcache_clean(const void *addr, size_t len) {
	for (uint32_t a = line_of(addr), end = (uint32_t)(uintptr_t)addr + len; a < end;
	        a += HAL_DCACHE_LINE)
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"(a) : "memory");
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

/* The buffers are whole lines (hal/os.h). */
void hal_dcache_invalidate(void *addr, size_t len) {
	for (uint32_t a = line_of(addr), end = (uint32_t)(uintptr_t)addr + len; a < end;
	        a += HAL_DCACHE_LINE)
		__asm__ volatile("mcr p15, 0, %0, c7, c6, 1" : : "r"(a) : "memory");
}

#define ALIGNED(a, b) ((((uintptr_t)(a) | (uintptr_t)(b)) & 3) == 0)
typedef uint32_t __attribute__((may_alias)) word_t;

void *memcpy(void *restrict dst, const void *restrict src, size_t n) {
	return memmove(dst, src, n);
}

void *memmove(void *dst, const void *src, size_t n) {
	uint8_t *d = dst;
	const uint8_t *s = src;

	if (d == s)
		return dst;
	if ((uintptr_t)d - (uintptr_t)s >= n) {
		if (ALIGNED(d, s))
			for (; n >= 4; n -= 4, d += 4, s += 4)
				*(word_t *)d = *(const word_t *)s;
		while (n--)
			*d++ = *s++;
		return dst;
	}
	d += n;
	s += n;
	if (ALIGNED(d, s))
		for (; n >= 4; n -= 4) {
			d -= 4;
			s -= 4;
			*(word_t *)d = *(const word_t *)s;
		}
	while (n--)
		*--d = *--s;
	return dst;
}

void *memset(void *dst, int c, size_t n) {
	uint8_t *d = dst;
	uint32_t w = (uint8_t)c * 0x01010101u;

	for (; n && ((uintptr_t)d & 3); n--)
		*d++ = (uint8_t)c;
	for (; n >= 4; n -= 4, d += 4)
		*(word_t *)d = w;
	while (n--)
		*d++ = (uint8_t)c;
	return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
	const uint8_t *x = a, *y = b;

	if (ALIGNED(x, y))
		for (; n >= 4 && *(const word_t *)x == *(const word_t *)y; n -= 4, x += 4, y += 4)
			;
	for (; n; n--, x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

int strncmp(const char *a, const char *b, size_t n) {
	for (; n; n--, a++, b++)
		if (*a != *b || !*a)
			return (unsigned char)*a - (unsigned char)*b;
	return 0;
}
