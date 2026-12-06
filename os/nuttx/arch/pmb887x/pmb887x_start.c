/* SPDX-License-Identifier: MIT */
/*
 * The chip's part of the boot (doc/architecture.md section 5, step 4). hal/src/boot/head.S runs
 * hal_boot_early() and then calls fw89_os_start() in SVC mode with IRQ and FIQ masked and its
 * stack at the top of SRAM. This file enables the MMU, initialises RAM, prints the banner and
 * enters NuttX in SYS mode on the idle stack, which follows .bss.
 */
#include <nuttx/config.h>

#include <stdint.h>

#include <nuttx/init.h>

#include <board.h>
#include <hal/boot.h>
#include <hal/usart.h>

#include "arm.h"
#include "arm_internal.h"
#include "chip.h"

/* The image header that fw89img mkimage fills in (tools/fw89img/README.md). */
#define HEADER_GIT_ID (*(const volatile uint32_t *)(0xA0080000u + 0x4C))
#define HEADER_FLAGS  (*(const volatile uint16_t *)(0xA0080000u + 0x50))
#define HEADER_DIRTY  0x1

/* The idle stack sits right after .bss (boards/pmb887x/scripts/ld.script); the heap follows. */
const uintptr_t g_idle_topstack = (uintptr_t)_ebss + CONFIG_IDLETHREAD_STACKSIZE;

void pmb887x_lowputs(const char *s) {
	for (; *s; s++) {
		if (*s == '\n')
			hal_usart0_putc('\r');
		hal_usart0_putc(*s);
	}
}

static void put_u32(uint32_t v, unsigned int base, unsigned int min_digits) {
	char buf[11];
	unsigned int n = 0;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v != 0 || n < min_digits);
	while (n > 0)
		hal_usart0_putc(buf[--n]);
}

/* "FW89 <git id> board=<b> hwid=<n> cpu=<MHz> os=nuttx": test/emu/nuttx_nsh.py matches it. */
static void banner(uint32_t boot_flags) {
	pmb887x_lowputs("FW89 ");
	put_u32(HEADER_GIT_ID, 16, 8);
	if (HEADER_FLAGS & HEADER_DIRTY)
		pmb887x_lowputs("-dirty");
	pmb887x_lowputs(" board=" FW89_BOARD_ID " hwid=");
	put_u32(hal_boot_hwid(), 10, 1);
	pmb887x_lowputs(" cpu=");
	put_u32(hal_clock_cpu_hz() / 1000000, 10, 1);
	pmb887x_lowputs(" os=nuttx\n");
	if (boot_flags & HAL_BOOT_SCU_WDT_ON)
		pmb887x_lowputs("WARN scu watchdog still on\n");
}

static void init_ram(void) {
	/* The linker script aligns all four to 4 bytes; arm_internal.h declares them as bytes. */
	const uint32_t *src = (const uint32_t *)_eronly;

	for (uint32_t *dst = (uint32_t *)_sdata; dst < (uint32_t *)_edata;)
		*dst++ = *src++;
	for (uint32_t *dst = (uint32_t *)_sbss; dst < (uint32_t *)_ebss;)
		*dst++ = 0;
}

_Noreturn void fw89_os_start(uint32_t boot_flags) {
	hal_usart0_init(CONFIG_UART0_BAUD);
	pmb887x_mmu_init();
	init_ram();
#ifdef USE_EARLYSERIALINIT
	arm_earlyserialinit();
#endif
	banner(boot_flags);
	pmb887x_fiq_init();
#ifdef CONFIG_PMB887X_FIQ_SELFTEST
	pmb887x_fiq_selftest();
#endif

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
