/* SPDX-License-Identifier: MIT */
/*
 * Page tables, high vectors and MMU/cache enable (doc/architecture.md section 4, "Memory map at
 * run time", and section 5 step 5; the shape follows the S0.1 spike).
 *
 * Runs once from fw89_os_start() with the MMU and D-cache off and before .data and .bss exist,
 * so it keeps its state on the stack. Everything in the board's g_pmb887x_map[] is identity
 * mapped. VA 0xFFFF0000 maps the vector page; VA 0 stays unmapped, so NULL dereferences abort.
 * The tables live in SRAM sections the linker script reserves (NOLOAD).
 */
#include <nuttx/config.h>

#include <stdint.h>
#include <string.h>

#ifdef CONFIG_PMB887X_SGOLD_DIAG
#include <board.h>
#include <hal/board.h>
#endif

#include "arm.h"
#include "chip.h"

#define L1_ENTRIES 4096
#define L2_ENTRIES 256
/* Coarse tables: the SRAM MiB, the ITCM MiB and the vector MiB. */
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
/* S66 mixed MiB pages at the bootcore, EEFULL, EELITE and DSP. */
#define L2_POOL    7
#elif defined(CONFIG_PMB887X_SGOLD_FULL)
/* S66 RAM boot: the MiB holding the first stock FFS sector is split. */
#define L2_POOL    4
#else
#define L2_POOL    3
#endif
#define VECTORS_VA 0xFFFF0000u
#define PAGE_SIZE  4096u

static uint32_t g_l1[L1_ENTRIES] __attribute__((aligned(16384), section(".pgtable.l1")));
static uint32_t g_l2[L2_POOL][L2_ENTRIES] __attribute__((aligned(1024), section(".pgtable.l2")));
static uint32_t g_vecpage[PAGE_SIZE / 4] __attribute__((aligned(PAGE_SIZE), section(".vecpage")));

extern const uint32_t pmb887x_vector_start[];
extern const uint32_t pmb887x_vector_end[];

static _Noreturn void map_error(const char *what) {
	pmb887x_lowputs("PANIC mmu: ");
	pmb887x_lowputs(what);
	pmb887x_lowputs("\n");
	for (;;)
		;
}

static uint32_t section_flags(uint8_t attr) {
	uint32_t f = PMD_TYPE_SECT | PMD_BIT4 | PMD_DOMAIN(0);

	switch (attr) {
		case PMB887X_ROM_CACHED:
			return f | PMD_SECT_WB; /* AP 0 with SCTLR.S: privileged read-only */
		case PMB887X_RAM_CACHED:
			return f | PMD_SECT_WB | PMD_SECT_AP_WRITE;
		default:
			return f | PMD_SECT_AP_WRITE;
	}
}

static uint32_t page_flags(uint8_t attr) {
	uint32_t f = PTE_TYPE_SMALL;

	switch (attr) {
		case PMB887X_ROM_CACHED:
			return f | PTE_CACHEABLE | PTE_BUFFERABLE | PTE_SMALL_AP_UNO_SRO;
		case PMB887X_RAM_CACHED:
			return f | PTE_CACHEABLE | PTE_BUFFERABLE | PTE_SMALL_AP_UNO_SRW;
		default:
			return f | PTE_SMALL_AP_UNO_SRW;
	}
}

static uint32_t *coarse_table(uint32_t va, unsigned int *used) {
	uint32_t *l1 = &g_l1[va >> 20];

	if ((*l1 & PMD_TYPE_MASK) == PMD_TYPE_COARSE)
		return (uint32_t *)(*l1 & PMD_COARSE_TEX_MASK);
	if (*l1 != 0)
		map_error("page inside a section");
	if (*used == L2_POOL)
		map_error("out of coarse tables");

	uint32_t *l2 = g_l2[(*used)++];
	memset(l2, 0, L2_ENTRIES * sizeof(uint32_t));
	*l1 = (uint32_t)l2 | PMD_TYPE_COARSE | PMD_BIT4 | PMD_DOMAIN(0);
	return l2;
}

static void map_pages(uint32_t pa, uint32_t va, uint32_t size, uint32_t flags, unsigned int *used) {
	for (uint32_t off = 0; off < size; off += PAGE_SIZE)
		coarse_table(va + off, used)[((va + off) >> 12) & 0xFF] = (pa + off) | flags;
}

static void map_region(const struct pmb887x_map *m, unsigned int *used) {
	if (((m->base | m->size) & (SECTION_SIZE - 1)) == 0) {
		for (uint32_t off = 0; off < m->size; off += SECTION_SIZE) {
			if (g_l1[(m->base + off) >> 20] != 0)
				map_error("overlapping sections");
			g_l1[(m->base + off) >> 20] = (m->base + off) | section_flags(m->attr);
		}
	} else if (((m->base | m->size) & (PAGE_SIZE - 1)) == 0) {
		map_pages(m->base, m->base, m->size, page_flags(m->attr), used);
	} else {
		map_error("region not page aligned");
	}
}

void pmb887x_mmu_init(void) {
	unsigned int used = 0;

	memset(g_l1, 0, sizeof(g_l1));
	for (size_t i = 0; i < g_pmb887x_nmap; i++)
		map_region(&g_pmb887x_map[i], &used);
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	if (fw89_board()->ram_size > CONFIG_RAM_SIZE) {
		const struct pmb887x_map extra = {CONFIG_RAM_START + CONFIG_RAM_SIZE,
		        fw89_board()->ram_size - CONFIG_RAM_SIZE, PMB887X_RAM_CACHED};
		map_region(&extra, &used);
	}
	/* A second flash die on CS2 (the SK65's) follows the first: stock FFS sectors, uncached. */
	const struct hal_board_facts *facts = hal_board_facts();
	if (facts->probed && facts->die[0].size_log2 == 25 && facts->die[1].size_log2) {
		const struct pmb887x_map die2 = {0xa2000000, 1u << facts->die[1].size_log2,
		        PMB887X_RAM_UNCACHED};
		map_region(&die2, &used);
	}
#endif
#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
	pmb887x_paging_map_l1(g_l1);
#endif

	const uint32_t *src = pmb887x_vector_start;
	uint32_t *dst = g_vecpage;
	while (src < pmb887x_vector_end)
		*dst++ = *src++;
	map_pages((uint32_t)g_vecpage, VECTORS_VA, PAGE_SIZE, page_flags(PMB887X_RAM_CACHED), &used);

	/* The tables were written with the D-cache off; walks read memory, so no clean is needed. */
	__asm__ volatile("mov r0, #0\n\t"
	                 "mcr p15, 0, r0, c7, c7, 0\n\t"  /* invalidate I and D caches */
	                 "mcr p15, 0, r0, c7, c10, 4\n\t" /* drain the write buffer */
	                 "mcr p15, 0, r0, c8, c7, 0\n\t"  /* invalidate the TLBs */
	                 "mcr p15, 0, %0, c2, c0, 0\n\t"  /* TTBR */
	                 "mcr p15, 0, %1, c3, c0, 0"      /* DACR: domain 0 client */
	        :
	        : "r"(g_l1), "r"(1)
	        : "r0", "memory");

	uint32_t sctlr;
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
	sctlr &= ~(CR_R | CR_A);
	sctlr |= CR_M | CR_C | CR_I | CR_V | CR_S;
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 0\n\t"
	                 "nop\n\t"
	                 "nop"
	        :
	        : "r"(sctlr)
	        : "memory");
}
