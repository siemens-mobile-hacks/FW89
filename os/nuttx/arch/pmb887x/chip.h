/* SPDX-License-Identifier: MIT */
/*
 * The PMB887x chip's interface to NuttX's common code ("chip.h") and to the board. No register
 * definitions here: board sources include this file and must not see them.
 */
#ifndef __ARCH_PMB887X_CHIP_H
#define __ARCH_PMB887X_CHIP_H

#include <nuttx/config.h>

/* The paged section of RAM-boot images (ld.script's PAGED_VBASE and PAGED_VSIZE, D89). */
#define PMB887X_PAGED_VBASE 0xA9000000
#define PMB887X_PAGED_VSIZE 0x00800000

#ifndef __ASSEMBLY__
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * One entry of the board's memory map, identity mapped (VA = PA). An entry whose address and
 * size are 1 MiB aligned becomes L1 sections; any other entry 4 KiB pages in a coarse table.
 */
struct pmb887x_map {
	uint32_t base;
	uint32_t size;
	uint8_t attr;
};

enum pmb887x_attr {
	PMB887X_ROM_CACHED,   /* code banks, XIP: read-only, write-back cacheable */
	PMB887X_RAM_CACHED,   /* SDRAM, SRAM: read-write, write-back */
	PMB887X_RAM_UNCACHED, /* NOR data banks: read-write, not cacheable, not bufferable */
	PMB887X_DEVICE,       /* peripherals: strongly ordered */
};

/* Provided by the board. */
extern const struct pmb887x_map g_pmb887x_map[];
extern const size_t g_pmb887x_nmap;

/* Builds the page tables, maps the vector page at 0xFFFF0000 and enables the MMU and caches. */
void pmb887x_mmu_init(void);

/* Clean a range of the D-cache and drain the write buffer (before a memory-to-device DMA). */
void pmb887x_dcache_clean(uintptr_t start, uintptr_t end);

/* Clean the D-cache and invalidate the I-cache over a range, then drain the write buffer: code
   written as data becomes executable. */
void pmb887x_code_sync(uintptr_t start, uintptr_t end);

/* FIQ: the watch over masked interrupts (pmb887x_timer.c); any other source routed to it is masked
   and logged from the timer tick. */
#define PMB887X_WATCH_IRQ 94 /* GPTU0 service request 5 */
/* From the FIQ: serves the PMIC watchdog; true when its lease ran out. */
bool pmb887x_watch_fired(void);
void pmb887x_masked_hang(const uint32_t *regs);
void pmb887x_fiq_init(void);
void pmb887x_fiq_report(void);
/* The interrupt counts behind hal_os_irq_count(). */
void pmb887x_irq_counts_reset(void);
#ifdef CONFIG_PMB887X_FIQ_SELFTEST
void pmb887x_fiq_selftest(void);
#endif

void pmb887x_lowputs(const char *s);

/* Debug builds: a line per step between the banner and the tick, so a log that stops there
   shows where. */
#ifdef CONFIG_DEBUG_FEATURES
#define PMB887X_MARK(step) pmb887x_lowputs("boot: " step "\n")
#else
#define PMB887X_MARK(step) ((void)0)
#endif

/* CONFIG_UART0_BAUD, or in a RAM-boot image the rate boot.sh's host is set to. */
uint32_t pmb887x_console_baud(void);

#ifdef CONFIG_FW89_RAMBOOT
/* pmb887x_paging.c. Coarse page tables for the paged range, from pmb887x_mmu_init(). */
void pmb887x_paging_map_l1(uint32_t *l1);
/* After .bss is cleared, before NuttX starts: every paged page unmapped, resident. */
void pmb887x_paging_init(void);
bool pmb887x_paging_overlaps(uintptr_t addr, size_t len);
#endif
#endif

#endif
