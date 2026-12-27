/* SPDX-License-Identifier: MIT */
/* CAPCOM channels as edge interrupts (doc/hw/sgold-accessory.md facts 5 and 6). */
#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <hal/capcom_edge.h>
#include <pmb887x.h>

#define RMC 1u

_Static_assert(HAL_EXTI_RISING == CAPCOM_CCM0_MOD0_RISING_EDGE &&
                       HAL_EXTI_FALLING == CAPCOM_CCM0_MOD0_FALLING_EDGE &&
                       HAL_EXTI_BOTH == CAPCOM_CCM0_MOD0_BOTH_EDGES,
        "a channel's mode is its edge");

static uint32_t base_of(struct hal_capcom_line l) {
	return l.unit ? CAPCOM1_BASE : CAPCOM0_BASE;
}

static volatile uint32_t *src_of(struct hal_capcom_line l) {
	return &CAPCOM_CC0_SRC(base_of(l)) - l.channel;
}

int hal_capcom_edge_attach(struct hal_capcom_line l, hal_irq_handler_t handler, void *arg) {
	const int irq = (l.unit ? VIC_CAPCOM1_CC0_IRQ : VIC_CAPCOM0_CC0_IRQ) + l.channel;
	hal_irqstate_t state = hal_irq_save();

	/* A module that is off answers every other register with a bus error. */
	if (CAPCOM_CLC(base_of(l)) & MOD_CLC_DISS)
		CAPCOM_CLC(base_of(l)) = RMC << MOD_CLC_RMC_SHIFT;
	hal_irq_restore(state);
	hal_capcom_edge(l, HAL_EXTI_OFF);
	int err = hal_irq_attach(irq, handler, arg);
	if (err == 0)
		hal_irq_enable(irq);
	return err;
}

void hal_capcom_edge(struct hal_capcom_line l, enum hal_exti_edge edge) {
	volatile uint32_t *ccm = l.channel < 4 ? &CAPCOM_CCM0(base_of(l)) : &CAPCOM_CCM1(base_of(l));
	const unsigned int shift = (l.channel & 3u) * 4u;
	hal_irqstate_t state = hal_irq_save();

	*src_of(l) = 0;
	*ccm = (*ccm & ~(CAPCOM_CCM0_MOD0 << shift)) | (uint32_t)edge << shift;
	*src_of(l) = MOD_SRC_CLRR;
	if (edge != HAL_EXTI_OFF)
		*src_of(l) = MOD_SRC_SRE;
	hal_irq_restore(state);
}
