/* SPDX-License-Identifier: MIT */
/*
 * The idle thread's body: the governor's wait for interrupt (platform/cpu.h, D70). IRQ stays
 * masked across the wait, so the interrupt that ends it is taken after the clock is back at
 * 208 MHz, as on the stock (doc/hw/clocks.md fact 15).
 */
#include <nuttx/config.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include <platform/cpu.h>

void up_idle(void) {
	irqstate_t flags = up_irq_save();

#ifdef CONFIG_PMB887X_SGOLD_DIAG
	/* Wait on the cable loader's clock. No SGOLD2 governor on this part. */
	__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" : : "r"(0) : "memory");
#else
	cpu_idle();
#endif
	up_irq_restore(flags);
}
