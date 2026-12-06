/* SPDX-License-Identifier: MIT */
/* os/bare's own calls, for the programs built on it: the first light and the HAL tests. */
#pragma once

#include <stdarg.h>
#include <stdint.h>

/* Copies .data and clears .bss. SDRAM must work: hal_boot_early() has set it up. */
void bare_init_ram(void);

/*
 * Exception stacks, the vectors (ITCM moves to address 0), the VIC with every source masked; then
 * IRQ is unmasked. Needs .data and .bss. Before it, hal_irq_attach() and hal_irq_enable() work
 * but no interrupt is taken.
 */
void bare_os_init(void);

/* Writes to the polled USART0 without a prefix or a newline; the format is hal_log()'s. */
void bare_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void bare_vprintf(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

/* Interrupts taken from sources without a handler; each such source is masked when it fires. */
uint32_t bare_irq_unhandled(void);
