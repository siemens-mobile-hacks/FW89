/* SPDX-License-Identifier: MIT */
/*
 * The chip's part of the boot (doc/architecture.md section 5, step 5). hal/src/boot/head.S runs
 * hal_boot_early() and then calls fw89_os_start() in SVC mode with IRQ and FIQ masked and its
 * stack at the top of SRAM. This file enables the MMU, initialises RAM, prints the banner and
 * enters NuttX in SYS mode on the idle stack, which follows .bss.
 */
#include <nuttx/config.h>

#include <stdint.h>
#include <string.h>

#include <nuttx/init.h>

#include <board.h>
#include <hal/board.h>
#include <hal/boot.h>
#include <hal/clock.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#include <hal/sgold.h>
#endif
#include <hal/usart.h>
#include <platform/imei.h>
#if defined(CONFIG_FS_SIEFFS) && \
    (!defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL))
#define FW89_LOGS
#include <platform/logs.h>
#endif

#include <platform/memprot.h>

#include "arm.h"
#include "arm_internal.h"
#include "chip.h"

/*
 * The image header that fw89img mkimage (or tools/ramboot/mkram.py) fills in
 * (tools/fw89img/README.md), at the image's first byte (ld.script).
 */
extern const uint8_t _fw89_header[];
#define HEADER_GIT_ID (*(const volatile uint32_t *)(_fw89_header + 0x4C))
#define HEADER_FLAGS  (*(const volatile uint16_t *)(_fw89_header + 0x50))
#define HEADER_DIRTY  0x1

#ifndef CONFIG_FW89_RAMBOOT
extern uint32_t _ssdram_text[], _esdram_text[];
extern const uint32_t _lsdram_text[];
#endif

/* The idle stack sits right after .bss (boards/pmb887x/scripts/ld.script); the heap follows. */
const uintptr_t g_idle_topstack = (uintptr_t)_ebss + CONFIG_IDLETHREAD_STACKSIZE;

#ifdef CONFIG_PMB887X_SGOLD_DIAG
/* The default flat heap ends at the link-time limit. The additional
 * mapped sections on Sirius can form a single contiguous heap. */
void up_allocate_heap(void **heap_start, size_t *heap_size) {
	*heap_start = (void *)g_idle_topstack;
	*heap_size = CONFIG_RAM_START + fw89_board()->ram_size - g_idle_topstack;
}
#endif

void pmb887x_lowputs(const char *s) {
#ifdef FW89_LOGS
	platform_log_feed(s, strlen(s));
#endif
	for (; *s; s++) {
		if (*s == '\n')
			hal_usart0_putc('\r');
		hal_usart0_putc(*s);
	}
}

static void put_u32(uint32_t v, unsigned int base, unsigned int min_digits) {
	char buf[12];
	unsigned int n = sizeof(buf) - 1;

	buf[n] = '\0';
	do {
		buf[--n] = "0123456789abcdef"[v % base];
		v /= base;
	} while ((v != 0 || sizeof(buf) - 1 - n < min_digits) && n > 0);
	pmb887x_lowputs(&buf[n]);
}

#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
/* "cs0 0020:8819 cfi 0200 64 MiB", an AMD die "cs0 0001:227e:2230 cfi 0002 32 MiB", or "cs0 none"
 * without a CFI answer. */
static void put_flash_id(const char *cs, const struct hal_boot_flash_id *id) {
	pmb887x_lowputs(cs);
	if (!id->size_log2) {
		pmb887x_lowputs(" none");
		return;
	}
	pmb887x_lowputs(" ");
	put_u32(id->vendor, 16, 4);
	pmb887x_lowputs(":");
	put_u32(id->device, 16, 4);
	if (id->device2) {
		pmb887x_lowputs(":");
		put_u32(id->device2, 16, 4);
	}
	pmb887x_lowputs(" cfi ");
	put_u32(id->cmdset, 16, 4);
	if (id->size_log2 >= 20 && id->size_log2 < 32) {
		pmb887x_lowputs(" ");
		put_u32(1u << (id->size_log2 - 20), 10, 1);
		pmb887x_lowputs(" MiB");
	} else {
		pmb887x_lowputs(" size 2^");
		put_u32(id->size_log2, 10, 1);
	}
}
#endif

uint32_t pmb887x_console_baud(void) {
	uint32_t baud = hal_boot_console_baud();

	return baud ? baud : CONFIG_UART0_BAUD;
}

#if defined(CONFIG_PMB887X_SGOLD_DIAG) || !defined(CONFIG_FW89_RAMBOOT)
/* "cpu: <MHz> MHz measured (<MHz> configured), line fill flash <ns> ns, sdram <ns> ns": the
 * banner's cpu= is decoded from the CGU; this line is timed by the STM (doc/hw/sgold-startup.md). */
static void measured_speed(void) {
	struct hal_clock_measured m;

	hal_clock_measure((uintptr_t)_fw89_header, g_idle_topstack, 64 * 1024, &m);
	pmb887x_lowputs("cpu: ");
	put_u32(m.cpu_khz / 1000, 10, 1);
	pmb887x_lowputs(".");
	put_u32(m.cpu_khz % 1000 / 100, 10, 1);
	pmb887x_lowputs(" MHz measured (");
	put_u32(hal_clock_cpu_hz() / 1000000, 10, 1);
	pmb887x_lowputs(" configured), line fill flash ");
	put_u32(m.flash_line_ns, 10, 1);
	pmb887x_lowputs(" ns, sdram ");
	put_u32(m.sdram_line_ns, 10, 1);
	pmb887x_lowputs(" ns\n");
}
#endif

/*
 * "FW89 <git id> board=<b> hwid=<n> cpu=<MHz> os=nuttx": test/emu/nuttx_nsh.py matches it. RAM-boot
 * images add " ram-boot (FFS read-write)": they write the phone's FFS (fw89_data.c,
 * test/emu/ramboot_test.py). Then "board: <b> image=<image>, <what the detection found>" (D84,
 * test/emu/board_detect_test.py).
 */
static void banner(uint32_t boot_flags) {
	pmb887x_lowputs("FW89 ");
	put_u32(HEADER_GIT_ID, 16, 8);
	if (HEADER_FLAGS & HEADER_DIRTY)
		pmb887x_lowputs("-dirty");
	pmb887x_lowputs(" board=");
	pmb887x_lowputs(fw89_board()->name);
	pmb887x_lowputs(" hwid=");
	put_u32(hal_board_hwid(hal_board_facts()), 10, 1);
	pmb887x_lowputs(" cpu=");
	put_u32(hal_clock_cpu_hz() / 1000000, 10, 1);
	pmb887x_lowputs(" os=nuttx");
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	if (boot_flags & HAL_BOOT_RAM)
		pmb887x_lowputs(" ram-boot");
#ifdef CONFIG_PMB887X_SGOLD_FULL
	pmb887x_lowputs(" (full, SieFFS) ram=");
#else
	pmb887x_lowputs(" (diagnostic, no flash writer) ram=");
#endif
	put_u32(fw89_board()->ram_size >> 20, 10, 1);
	pmb887x_lowputs("M");
#else
	if (boot_flags & HAL_BOOT_RAM)
		pmb887x_lowputs(" ram-boot (FFS read-write)");
#endif
	pmb887x_lowputs("\n");
	char facts[160];
	hal_board_facts_text(hal_board_facts(), facts, sizeof(facts));
	pmb887x_lowputs("board: ");
	pmb887x_lowputs(fw89_board()->name);
	pmb887x_lowputs(" image=" FW89_IMAGE_ID ", ");
	pmb887x_lowputs(facts);
	pmb887x_lowputs("\n");
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	char generic[200];
	if (hal_sgold_generic_text(generic, sizeof(generic))) {
		pmb887x_lowputs("board: ");
		pmb887x_lowputs(generic);
		pmb887x_lowputs("\n");
	}
#endif
#if defined(CONFIG_PMB887X_SGOLD_DIAG) || !defined(CONFIG_FW89_RAMBOOT)
	/* Compare direct flash and unused SDRAM before the heap starts. The
	 * SGOLD2 RAM loader maps the image through demand paging instead. */
	measured_speed();
#endif
#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
	static const char *const layouts[] = {
	        [HAL_FLASH_ONE_64] = "cs0 64 MiB",
	        [HAL_FLASH_TWO_32] = "cs0 32 MiB, cs2 32 MiB at 0xa2000000",
	        [HAL_FLASH_CS2_NONE] = "cs0 64 MiB, no die on cs2",
	};
	static const char *const bases[] = {
	        [HAL_FLASH_BY_BOARD] = "board",
	        [HAL_FLASH_BY_ID] = "id",
	        [HAL_FLASH_BY_READS] = "reads",
	};
	const struct hal_boot_flash_probe *f = hal_boot_flash_probe();

	pmb887x_lowputs("flash: ");
	pmb887x_lowputs(f->layout >= HAL_FLASH_ONE_64 && f->layout <= HAL_FLASH_CS2_NONE
	                        ? layouts[f->layout]
	                        : "?");
	pmb887x_lowputs(" by ");
	pmb887x_lowputs(f->basis >= HAL_FLASH_BY_BOARD && f->basis <= HAL_FLASH_BY_READS
	                        ? bases[f->basis]
	                        : "?");
	pmb887x_lowputs(" (");
	put_u32(f->low, 16, 8);
	pmb887x_lowputs(" ");
	put_u32(f->high, 16, 8);
	pmb887x_lowputs(" ");
	put_u32(f->cs2, 16, 8);
	pmb887x_lowputs(")\nflash id:");
	put_flash_id(" cs0", &f->id[0]);
	put_flash_id(", cs2", &f->id[1]);
	pmb887x_lowputs("\n");
#endif
#if !defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL)
	char imei[128];
	platform_imei_line(imei, sizeof(imei));
	pmb887x_lowputs(imei);
	pmb887x_lowputs("\n");
#endif
	if (boot_flags & HAL_BOOT_SCU_WDT_ON)
		pmb887x_lowputs("WARN scu watchdog still on\n");
}

static void init_ram(void) {
#ifndef CONFIG_FW89_RAMBOOT
	/* The hot code (ld.script, .sdram_text) is fetched by the I-side from memory: the copy
	   leaves the D-cache, and no stale I-line may stay for those addresses. */
	const uint32_t *code = _lsdram_text;

	for (uint32_t *dst = _ssdram_text; dst < _esdram_text;)
		*dst++ = *code++;
	pmb887x_code_sync((uintptr_t)_ssdram_text, (uintptr_t)_esdram_text);
#endif
	/* The linker script aligns all four to 4 bytes; arm_internal.h declares them as bytes. */
	const uint32_t *src = (const uint32_t *)_eronly;

	for (uint32_t *dst = (uint32_t *)_sdata; dst < (uint32_t *)_edata;)
		*dst++ = *src++;
	for (uint32_t *dst = (uint32_t *)_sbss; dst < (uint32_t *)_ebss;)
		*dst++ = 0;
}

_Noreturn void fw89_os_start(uint32_t boot_flags) {
	hal_usart0_init(pmb887x_console_baud());
	pmb887x_mmu_init();
	init_ram();
#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
	pmb887x_paging_init();
#endif
	memprot_lock_image();
#ifdef USE_EARLYSERIALINIT
	arm_earlyserialinit();
#endif
	banner(boot_flags);
	pmb887x_fiq_init();
#ifdef CONFIG_PMB887X_FIQ_SELFTEST
	pmb887x_fiq_selftest();
#endif
	PMB887X_MARK("fiq stack set, nx_start");

	/* NuttX runs its threads and exception handlers in SYS mode; the exception modes' banked
	 * stack pointers are scratch registers for arch/arm/src/arm/arm_vectors.S.
	 */
	__asm__ volatile("msr cpsr_c, %0\n\t"
	                 "mov sp, %1\n\t"
	                 "mov fp, #0\n\t"
	                 "mov lr, #0\n\t"
	                 "b nx_start"
	        :
	        : "r"(PSR_MODE_SYS | PSR_I_BIT | PSR_F_BIT), "r"(g_idle_topstack)
	        : "memory");
	__builtin_unreachable();
}
