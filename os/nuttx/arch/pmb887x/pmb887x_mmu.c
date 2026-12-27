/* SPDX-License-Identifier: MIT */
/*
 * Page tables, high vectors and MMU/cache enable (doc/architecture.md section 4, "Memory map at
 * run time", and section 5 step 5).
 *
 * pmb887x_mmu_init() runs once from fw89_os_start() with the MMU and D-cache off and before
 * .data and .bss exist, so it keeps its state on the stack. Everything in the board's
 * g_pmb887x_map[] is identity mapped. VA 0xFFFF0000 maps the vector page; VA 0 stays unmapped,
 * so NULL dereferences abort. The tables live in SRAM sections the linker script reserves
 * (NOLOAD).
 *
 * Later, memprot_set() (platform/memprot.h, D111) changes single pages of RAM: a section is split
 * into a coarse table from g_l2dyn (in SDRAM) the first time, and merged back when its pages are
 * all read-write again. memprot_lock_image() makes the code the image placed in RAM, the vector
 * page and every page table read-only; the tables are written afterwards only here, with domain
 * 0 switched to manager (no permission checks) and interrupts off for the few instructions.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <nuttx/irq.h>

#include <platform/memprot.h>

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
#else
#define L2_POOL    3
#endif
#define VECTORS_VA 0xFFFF0000u
#define DEVICES_VA 0xF0000000u
#define PAGE_SIZE  4096u

static uint32_t g_l1[L1_ENTRIES] __attribute__((aligned(16384), section(".pgtable.l1")));
static uint32_t g_l2[L2_POOL][L2_ENTRIES] __attribute__((aligned(1024), section(".pgtable.l2")));
static uint32_t g_vecpage[PAGE_SIZE / 4] __attribute__((aligned(PAGE_SIZE), section(".vecpage")));
/* Coarse tables for sections memprot_set() splits: program code, guard pages, .sdram_text. */
#define L2_DYN     24
static uint32_t g_l2dyn[L2_DYN][L2_ENTRIES] __attribute__((aligned(PAGE_SIZE), section(".pgtable.dyn")));
static uint32_t g_l2dyn_used;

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
	sctlr &= ~CR_R;
	/* A: an unaligned access aborts, as in the stock, instead of moving rotated data. */
	sctlr |= CR_A | CR_M | CR_C | CR_I | CR_V | CR_S;
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 0\n\t"
	                 "nop\n\t"
	                 "nop"
	        :
	        : "r"(sctlr)
	        : "memory");
}

/* --- Run-time protection (platform/memprot.h) ---------------------------------------------- */

#define DACR_CLIENT  1u
#define DACR_MANAGER 3u

static void dacr(uint32_t v) {
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(v) : "memory");
}

static void clean_line(const void *p) {
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"((uintptr_t)p & ~31u) : "memory");
}

static void drain_and_flush_tlb(void) {
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\t"
	                 "mcr p15, 0, %0, c8, c7, 0"
	        :
	        : "r"(0)
	        : "memory");
}

static bool in_ram(uint32_t va, uint32_t size) {
	for (size_t i = 0; i < g_pmb887x_nmap; i++) {
		const struct pmb887x_map *m = &g_pmb887x_map[i];
		if (m->attr == PMB887X_RAM_CACHED && va >= m->base && size <= m->size &&
		        va - m->base <= m->size - size)
			return true;
	}
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	/* The part the image isn't linked for, mapped at start and in the heap. */
	const uint32_t ram = fw89_board()->ram_size, at = va - CONFIG_RAM_START;
	return ram > CONFIG_RAM_SIZE && at < ram && size <= ram - at;
#else
	return false;
#endif
}

/* The small-page entry that maps PA like section entry SECT does. */
static uint32_t page_of_section(uint32_t sect, uint32_t pa) {
	uint32_t e = (pa & PTE_SMALL_TEX_MASK) | PTE_TYPE_SMALL |
	             (sect & (PMD_SECT_CACHEABLE | PMD_SECT_BUFFERABLE));
	return e | ((sect & PMD_SECT_AP_WRITE) ? PTE_SMALL_AP_UNO_SRW : PTE_SMALL_AP_UNO_SRO);
}

static int dyn_index(const uint32_t *l2) {
	uintptr_t off = (uintptr_t)l2 - (uintptr_t)g_l2dyn;
	return off < sizeof(g_l2dyn) ? (int)(off / sizeof(g_l2dyn[0])) : -1;
}

static uint32_t *split(uint32_t va) {
	uint32_t *l1 = &g_l1[va >> 20];
	if ((*l1 & PMD_TYPE_MASK) == PMD_TYPE_COARSE)
		return (uint32_t *)(*l1 & PMD_COARSE_TEX_MASK);
	if ((*l1 & PMD_TYPE_MASK) != PMD_TYPE_SECT)
		return NULL;
	/* g_l2dyn is in SDRAM. The code that runs while SDRAM refreshes itself uses device registers, so
	   their sections stay whole; the SRAM's MiB has its table in g_l2 (doc/sleep.md). */
	if (va >= DEVICES_VA)
		return NULL;
	for (unsigned i = 0; i < L2_DYN; i++) {
		if (g_l2dyn_used & (1u << i))
			continue;
		g_l2dyn_used |= 1u << i;
		uint32_t *l2 = g_l2dyn[i];
		uint32_t base = *l1 & PMD_SECT_TEX_MASK;
		for (unsigned k = 0; k < L2_ENTRIES; k++) {
			l2[k] = page_of_section(*l1, base + k * PAGE_SIZE);
			if ((k & 7) == 7)
				clean_line(&l2[k]);
		}
		*l1 = (uint32_t)l2 | PMD_TYPE_COARSE | PMD_BIT4 | PMD_DOMAIN(0);
		clean_line(l1);
		return l2;
	}
	return NULL;
}

/* Back to one section if every page of a split section maps it read-write, in order. */
static void merge(uint32_t va) {
	uint32_t *l1 = &g_l1[va >> 20];
	if ((*l1 & PMD_TYPE_MASK) != PMD_TYPE_COARSE)
		return;
	uint32_t *l2 = (uint32_t *)(*l1 & PMD_COARSE_TEX_MASK);
	int idx = dyn_index(l2);
	if (idx < 0)
		return;
	uint32_t base = l2[0] & PTE_SMALL_TEX_MASK, cb = l2[0] & (PTE_CACHEABLE | PTE_BUFFERABLE);
	if (base & (SECTION_SIZE - 1))
		return;
	for (unsigned k = 0; k < L2_ENTRIES; k++)
		if (l2[k] != (((base + k * PAGE_SIZE) | PTE_TYPE_SMALL | cb | PTE_SMALL_AP_UNO_SRW)))
			return;
	*l1 = base | PMD_TYPE_SECT | PMD_BIT4 | PMD_DOMAIN(0) | cb | PMD_SECT_AP_WRITE;
	clean_line(l1);
	g_l2dyn_used &= ~(1u << idx);
}

static int set_pages(uint32_t va, uint32_t size, enum memprot prot) {
	/* Enough free tables first, so that a failure changes nothing. */
	unsigned need = 0, free = 0;
	for (uint32_t mib = va >> 20; mib <= (va + size - 1) >> 20; mib++)
		need += (g_l1[mib] & PMD_TYPE_MASK) == PMD_TYPE_SECT;
	for (unsigned i = 0; i < L2_DYN; i++)
		free += !(g_l2dyn_used & (1u << i));
	if (need > free)
		return -ENOMEM;
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t *l2 = split(va + off);
		if (!l2)
			return -EINVAL;
		uint32_t *pte = &l2[((va + off) >> 12) & 0xFF];
		uint32_t e = (*pte & ~(PTE_TYPE_MASK | PTE_SMALL_AP_MASK)) | PTE_TYPE_SMALL;
		switch (prot) {
			case MEMPROT_RW:
				e |= PTE_SMALL_AP_UNO_SRW;
				break;
			case MEMPROT_RO:
				e |= PTE_SMALL_AP_UNO_SRO;
				break;
			default:
				/* Faults; the address and attributes stay for the way back. */
				e = (e & ~PTE_TYPE_MASK) | PTE_SMALL_AP_UNO_SRW;
				break;
		}
		*pte = e;
		clean_line(pte);
	}
	if (prot == MEMPROT_RW)
		for (uint32_t mib = va >> 20; mib <= (va + size - 1) >> 20; mib++)
			merge(mib << 20);
	return 0;
}

int memprot_set(void *addr, size_t size, enum memprot prot) {
	uint32_t va = (uint32_t)(uintptr_t)addr;
	if (!size || ((va | size) & (PAGE_SIZE - 1)) || !in_ram(va, size))
		return -EINVAL;
	irqstate_t flags = up_irq_save();
	dacr(DACR_MANAGER);
	int ret = set_pages(va, size, prot);
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
	return ret;
}

static bool in_window(uint32_t va, uint32_t size) {
	return va >= MEMPROT_WINDOW_START && size <= MEMPROT_WINDOW_END - va &&
	       va - MEMPROT_WINDOW_START <= MEMPROT_WINDOW_END - MEMPROT_WINDOW_START - size;
}

/* Clean and invalidate the D-cache lines of [va, va + size). */
static void flush_lines(uint32_t va, uint32_t size) {
	for (uint32_t p = va & ~31u; p < va + size; p += 32)
		__asm__ volatile("mcr p15, 0, %0, c7, c14, 1" : : "r"(p) : "memory");
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

int memprot_map(uint32_t va, uint32_t pa, size_t size, enum memprot prot) {
	if (!size || ((va | pa | size) & (PAGE_SIZE - 1)) || !in_window(va, size) ||
	        prot == MEMPROT_NONE)
		return -EINVAL;
	bool ram = in_ram(pa, size);
	if (!ram && prot == MEMPROT_RW)
		return -EINVAL;
	if (ram)
		flush_lines(pa, size);
	irqstate_t flags = up_irq_save();
	unsigned need = 0, free = 0;
	for (uint32_t mib = va >> 20; mib <= (va + size - 1) >> 20; mib++)
		need += g_l1[mib] == 0;
	for (unsigned i = 0; i < L2_DYN; i++)
		free += !(g_l2dyn_used & (1u << i));
	if (need > free) {
		up_irq_restore(flags);
		return -ENOMEM;
	}
	dacr(DACR_MANAGER);
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t *l1 = &g_l1[(va + off) >> 20];
		if (*l1 == 0) {
			for (unsigned i = 0; i < L2_DYN; i++) {
				if (g_l2dyn_used & (1u << i))
					continue;
				g_l2dyn_used |= 1u << i;
				memset(g_l2dyn[i], 0, sizeof(g_l2dyn[i]));
				for (unsigned k = 0; k < L2_ENTRIES; k += 8)
					clean_line(&g_l2dyn[i][k]);
				*l1 = (uint32_t)g_l2dyn[i] | PMD_TYPE_COARSE | PMD_BIT4 | PMD_DOMAIN(0);
				clean_line(l1);
				break;
			}
		}
		uint32_t *pte = &((uint32_t *)(*l1 & PMD_COARSE_TEX_MASK))[((va + off) >> 12) & 0xFF];
		*pte = (pa + off) | PTE_TYPE_SMALL | PTE_CACHEABLE | PTE_BUFFERABLE |
		       (prot == MEMPROT_RW ? PTE_SMALL_AP_UNO_SRW : PTE_SMALL_AP_UNO_SRO);
		clean_line(pte);
	}
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
	if (prot == MEMPROT_RO)
		memprot_sync_code((const void *)(uintptr_t)va, size);
	return 0;
}

void memprot_unmap(uint32_t va, size_t size) {
	if (!size || ((va | size) & (PAGE_SIZE - 1)) || !in_window(va, size))
		return;
	flush_lines(va, size);
	irqstate_t flags = up_irq_save();
	dacr(DACR_MANAGER);
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t *l1 = &g_l1[(va + off) >> 20];
		if ((*l1 & PMD_TYPE_MASK) != PMD_TYPE_COARSE)
			continue;
		uint32_t *l2 = (uint32_t *)(*l1 & PMD_COARSE_TEX_MASK);
		l2[((va + off) >> 12) & 0xFF] = 0;
		clean_line(&l2[((va + off) >> 12) & 0xFF]);
		bool empty = true;
		for (unsigned k = 0; k < L2_ENTRIES && empty; k++)
			empty = l2[k] == 0;
		int idx = dyn_index(l2);
		if (empty && idx >= 0) {
			*l1 = 0;
			clean_line(l1);
			g_l2dyn_used &= ~(1u << idx);
		}
	}
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
	__asm__ volatile("mcr p15, 0, %0, c7, c5, 0" : : "r"(0) : "memory");
}

/* Flash memprot_flash_cache() made cached at run time (the apps area, once the storage knows where
 * it lies): a code bank from then on. */
#define CACHED_FLASH 4
static struct {
	uint32_t start, end;
} g_cached_flash[CACHED_FLASH];

static bool in_cached_flash(uint32_t va, uint32_t size) {
	for (unsigned i = 0; i < CACHED_FLASH; i++)
		if (va >= g_cached_flash[i].start && va < g_cached_flash[i].end &&
		        size <= g_cached_flash[i].end - va)
			return true;
	return false;
}

static bool in_code_banks(uint32_t va, uint32_t size) {
	if (in_cached_flash(va, size))
		return true;
	for (size_t i = 0; i < g_pmb887x_nmap; i++) {
		const struct pmb887x_map *m = &g_pmb887x_map[i];
		if (m->attr == PMB887X_ROM_CACHED && va >= m->base && size <= m->size &&
		        va - m->base <= m->size - size)
			return true;
	}
	return false;
}

static void invalidate_lines(uint32_t va, uint32_t size) {
	for (uint32_t p = va & ~31u; p < va + size; p += 32)
		__asm__ volatile("mcr p15, 0, %0, c7, c6, 1" : : "r"(p) : "memory");
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\t"
	                 "mcr p15, 0, %0, c7, c5, 0"
	        :
	        : "r"(0)
	        : "memory");
}

/* Back to one section if a split section's pages map it in order with one set of flags. */
static void merge_same(uint32_t va) {
	uint32_t *l1 = &g_l1[va >> 20];
	if ((*l1 & PMD_TYPE_MASK) != PMD_TYPE_COARSE)
		return;
	uint32_t *l2 = (uint32_t *)(*l1 & PMD_COARSE_TEX_MASK);
	int idx = dyn_index(l2);
	if (idx < 0)
		return;
	uint32_t base = l2[0] & PTE_SMALL_TEX_MASK, flags = l2[0] & ~PTE_SMALL_TEX_MASK;
	if (base & (SECTION_SIZE - 1))
		return;
	for (unsigned k = 1; k < L2_ENTRIES; k++)
		if (l2[k] != ((base + k * PAGE_SIZE) | flags))
			return;
	uint32_t s = base | PMD_TYPE_SECT | PMD_BIT4 | PMD_DOMAIN(0) |
	             (flags & (PTE_CACHEABLE | PTE_BUFFERABLE));
	if ((flags & PTE_SMALL_AP_MASK) == PTE_SMALL_AP_UNO_SRW)
		s |= PMD_SECT_AP_WRITE;
	*l1 = s;
	clean_line(l1);
	g_l2dyn_used &= ~(1u << idx);
}

/* Flash mapped uncached (the data banks, where an apps area may lie): already writable. */
static bool in_uncached_flash(uint32_t va, uint32_t size) {
	for (size_t i = 0; i < g_pmb887x_nmap; i++) {
		const struct pmb887x_map *m = &g_pmb887x_map[i];
		if (m->attr == PMB887X_RAM_UNCACHED && m->base >= 0xA0000000u && va >= m->base &&
		        size <= m->size && va - m->base <= m->size - size)
			return true;
	}
	return false;
}

static int flash_pages(uint32_t va, uint32_t size, bool open) {
	if (size && !((va | size) & (PAGE_SIZE - 1)) && in_uncached_flash(va, size) &&
	        !in_cached_flash(va, size))
		return 0;
	if (!size || ((va | size) & (PAGE_SIZE - 1)) || !in_code_banks(va, size))
		return -EINVAL;
	invalidate_lines(va, size);
	irqstate_t flags = up_irq_save();
	unsigned need = 0, free = 0;
	for (uint32_t mib = va >> 20; mib <= (va + size - 1) >> 20; mib++)
		need += (g_l1[mib] & PMD_TYPE_MASK) == PMD_TYPE_SECT;
	for (unsigned i = 0; i < L2_DYN; i++)
		free += !(g_l2dyn_used & (1u << i));
	if (open && need > free) {
		up_irq_restore(flags);
		return -ENOMEM;
	}
	dacr(DACR_MANAGER);
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t *l2 = split(va + off);
		if (!l2)
			break;
		uint32_t *pte = &l2[((va + off) >> 12) & 0xFF];
		uint32_t e = (*pte & PTE_SMALL_TEX_MASK) | PTE_TYPE_SMALL;
		*pte = open ? e | PTE_SMALL_AP_UNO_SRW
		            : e | PTE_CACHEABLE | PTE_BUFFERABLE | PTE_SMALL_AP_UNO_SRO;
		clean_line(pte);
	}
	if (!open)
		for (uint32_t mib = va >> 20; mib <= (va + size - 1) >> 20; mib++)
			merge_same(mib << 20);
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
	invalidate_lines(va, size);
	return 0;
}

int memprot_flash_open(uint32_t addr, size_t size) {
	return flash_pages(addr, size, true);
}

void memprot_flash_close(uint32_t addr, size_t size) {
	flash_pages(addr, size, false);
}

/* Pages of flash in a data bank: cached and read-only, or uncached and writable again. Whole MiB
 * change their section, so that only the range's two ends may need a page table. */
static int recache(uint32_t addr, uint32_t size, bool cached) {
	irqstate_t flags = up_irq_save();
	unsigned need = 0, free = 0;
	for (uint32_t va = addr; va < addr + size; va = (va | (SECTION_SIZE - 1)) + 1)
		need += (g_l1[va >> 20] & PMD_TYPE_MASK) == PMD_TYPE_SECT &&
		        ((va & (SECTION_SIZE - 1)) || addr + size - va < SECTION_SIZE);
	for (unsigned i = 0; i < L2_DYN; i++)
		free += !(g_l2dyn_used & (1u << i));
	if (need > free) {
		up_irq_restore(flags);
		return -ENOMEM;
	}
	dacr(DACR_MANAGER);
	for (uint32_t va = addr; va < addr + size;) {
		uint32_t *l1 = &g_l1[va >> 20];
		if (!(va & (SECTION_SIZE - 1)) && addr + size - va >= SECTION_SIZE &&
		        (*l1 & PMD_TYPE_MASK) == PMD_TYPE_SECT) {
			*l1 = va | section_flags(cached ? PMB887X_ROM_CACHED : PMB887X_RAM_UNCACHED);
			clean_line(l1);
			va += SECTION_SIZE;
			continue;
		}
		uint32_t *pte = &split(va)[(va >> 12) & 0xFF];
		*pte = va | page_flags(cached ? PMB887X_ROM_CACHED : PMB887X_RAM_UNCACHED);
		clean_line(pte);
		va += PAGE_SIZE;
		if (!(va & (SECTION_SIZE - 1)) || va == addr + size)
			merge_same(va - PAGE_SIZE);
	}
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
	invalidate_lines(addr, size);
	return 0;
}

int memprot_flash_cache(uint32_t addr, size_t size) {
	if (!size || ((addr | size) & (PAGE_SIZE - 1)) || addr + size < addr)
		return -EINVAL;
	for (uint32_t off = 0; off < size; off += PAGE_SIZE)
		if (!in_uncached_flash(addr + off, PAGE_SIZE) || in_cached_flash(addr + off, PAGE_SIZE))
			return -EINVAL;
	unsigned slot = 0;
	while (slot < CACHED_FLASH && g_cached_flash[slot].end)
		slot++;
	if (slot == CACHED_FLASH)
		return -ENOMEM;
	int ret = recache(addr, size, true);
	if (ret)
		return ret;
	g_cached_flash[slot].start = addr;
	g_cached_flash[slot].end = addr + size;
	return 0;
}

int memprot_flash_data(uint32_t addr, size_t size) {
	if (!size || ((addr | size) & (PAGE_SIZE - 1)) || !in_code_banks(addr, size))
		return -EINVAL;
	return recache(addr, size, false);
}

int memprot_flash_uncache(uint32_t addr, size_t size) {
	if (!size || ((addr | size) & (PAGE_SIZE - 1)) || !in_cached_flash(addr, size))
		return -EINVAL;
	unsigned slot = 0;
	while (addr < g_cached_flash[slot].start || addr >= g_cached_flash[slot].end)
		slot++;
	if (addr + size != g_cached_flash[slot].end)
		return -EINVAL;
	int ret = recache(addr, size, false);
	if (ret)
		return ret;
	g_cached_flash[slot].end = addr;
	if (addr == g_cached_flash[slot].start)
		g_cached_flash[slot].start = g_cached_flash[slot].end = 0;
	return 0;
}

int memprot_is_guard(const void *addr) {
	uint32_t va = (uint32_t)(uintptr_t)addr;
	uint32_t l1 = g_l1[va >> 20];
	if ((l1 & PMD_TYPE_MASK) != PMD_TYPE_COARSE || !in_ram(va & ~(PAGE_SIZE - 1), PAGE_SIZE))
		return 0;
	uint32_t pte = ((uint32_t *)(l1 & PMD_COARSE_TEX_MASK))[(va >> 12) & 0xFF];
	return (pte & PTE_TYPE_MASK) == PTE_TYPE_FAULT && (pte & PTE_SMALL_TEX_MASK) != 0;
}

void memprot_sync_code(const void *addr, size_t size) {
	uintptr_t p = (uintptr_t)addr & ~31u, end = (uintptr_t)addr + size;
	for (; p < end; p += 32)
		clean_line((const void *)p);
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\t" /* drain the write buffer */
	                 "mcr p15, 0, %0, c7, c5, 0"      /* invalidate the I-cache */
	        :
	        : "r"(0)
	        : "memory");
}

/* SRAM pages of the coarse table that maps the internal SRAM, made read-only one by one. */
static void sram_ro(uint32_t start, uint32_t end) {
	uint32_t *l2 = (uint32_t *)(g_l1[start >> 20] & PMD_COARSE_TEX_MASK);
	for (uint32_t va = start & ~(PAGE_SIZE - 1); va < end; va += PAGE_SIZE) {
		uint32_t *pte = &l2[(va >> 12) & 0xFF];
		*pte = (*pte & ~PTE_SMALL_AP_MASK) | PTE_SMALL_AP_UNO_SRO;
		clean_line(pte);
	}
}

extern uint8_t _ssdram_ro[], _esdram_ro[];

void memprot_lock_image(void) {
	irqstate_t flags = up_irq_save();
	dacr(DACR_MANAGER);
	/* Code in SDRAM: .sdram_text of a flash image, everything up to .data in a RAM boot. */
	uint32_t s = (uint32_t)_ssdram_ro, e = (uint32_t)_esdram_ro;
	if (e > s)
		set_pages(s, e - s, MEMPROT_RO);
	/* The vector page, at VECTORS_VA and at its SRAM address. */
	uint32_t *vl2 = (uint32_t *)(g_l1[VECTORS_VA >> 20] & PMD_COARSE_TEX_MASK);
	uint32_t *vpte = &vl2[(VECTORS_VA >> 12) & 0xFF];
	*vpte = (*vpte & ~PTE_SMALL_AP_MASK) | PTE_SMALL_AP_UNO_SRO;
	clean_line(vpte);
	/* The page tables: L1, the vector page and the boot pool in SRAM, the dynamic pool. */
	sram_ro((uint32_t)g_l1, (uint32_t)g_l1 + sizeof(g_l1));
	sram_ro((uint32_t)g_vecpage, (uint32_t)g_vecpage + sizeof(g_vecpage));
	sram_ro((uint32_t)g_l2, (uint32_t)g_l2 + sizeof(g_l2));
	set_pages((uint32_t)g_l2dyn, sizeof(g_l2dyn), MEMPROT_RO);
	drain_and_flush_tlb();
	dacr(DACR_CLIENT);
	up_irq_restore(flags);
}
