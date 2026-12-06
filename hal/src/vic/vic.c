/* SPDX-License-Identifier: MIT */
/* The VIC (doc/hw/interrupts.md facts 7-9); the same register use as the NuttX chip's irq code. */
#include <pmb887x.h>
#include <hal/vic.h>

_Static_assert(HAL_VIC_SOURCES == VIC_IRQ_COUNT, "the bsp's VIC source count");

#define MAX_FRAMES 15

void hal_vic_init(void) {
	for (int irq = 0; irq < HAL_VIC_SOURCES; irq++)
		VIC_CON(irq) = 0;
	VIC_IRQ_CON = 0;
	VIC_FIQ_CON = 0;
	/* An ACK with no frame open is ignored (fact 8), so this closes whatever was left open. */
	for (int i = 0; i < MAX_FRAMES; i++) {
		VIC_IRQ_ACK = 1;
		VIC_FIQ_ACK = 1;
	}
}

void hal_vic_set_prio(int irq, int prio) {
	if (irq > 0 && irq < HAL_VIC_SOURCES)
		VIC_CON(irq) = (uint32_t)prio & VIC_CON_PRIORITY;
}

int hal_vic_irq_claim(void) {
	return (int)(VIC_IRQ_CURRENT & VIC_IRQ_CURRENT_NUM);
}

void hal_vic_irq_done(void) {
	VIC_IRQ_ACK = 1;
}
