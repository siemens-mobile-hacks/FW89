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

	cpu_idle();
	up_irq_restore(flags);
}
