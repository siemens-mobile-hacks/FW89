/* SPDX-License-Identifier: MIT */
#include <stdlib.h>

#include <hal/gpio.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "../../lib/check.h"

#define PHASE4   (CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N)
#define MMCI_MUX (CGU_CON3_MMCI_CLKSEL | CGU_CON3_MMCI_CLKDIV)

static uint32_t osc, con2, con3 = CGU_CON3_MMCI_CLKSEL_DISABLE;
static uint32_t card_regs[0x1100 / sizeof(uint32_t)];
static unsigned int phase_waits;
static bool phase_ready;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	switch (addr) {
	case CGU_BASE + 0xA0:
		return &osc;
	case CGU_BASE + 0xAC:
		return &con2;
	case CGU_BASE + 0xB4:
		return &con3;
	default:
		if (addr < MMCI_BASE || addr >= MMCI_BASE + sizeof(card_regs)) {
			fprintf(stderr, "Unexpected MMIO access at 0x%08x\n", addr);
			abort();
		}
		CHECK((con3 & MMCI_MUX) == CGU_CON3_MMCI_CLKSEL_PHASE4);
		CHECK(phase_ready);
		return &card_regs[(addr - MMCI_BASE) / sizeof(uint32_t)];
	}
}

void hal_udelay(uint32_t us) {
	if ((con3 & CGU_CON3_MMCI_CLKSEL) == CGU_CON3_MMCI_CLKSEL_DISABLE) {
		CHECK((osc & PHASE4) == PHASE4);
		CHECK(us >= 1);
		phase_ready = true;
		phase_waits++;
	}
}

void hal_msleep(uint32_t ms) {
	(void)ms;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	(void)pin;
	(void)config;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

int main(void) {
	hal_mmci_power_on();
	CHECK_INT(phase_waits, 1);
	CHECK_INT(MMCI_CLC, 4u << MOD_CLC_RMC_SHIFT);

	hal_mmci_run(false);
	CHECK_INT(con3 & CGU_CON3_MMCI_CLKSEL, CGU_CON3_MMCI_CLKSEL_DISABLE);
	CHECK_INT(osc & PHASE4, 0);
	phase_ready = false;
	hal_mmci_run(true);
	CHECK_INT(phase_waits, 2);
	CHECK(MCI_CLOCK & MCI_CLOCK_ENABLE);

	con2 = CGU_CON2_CLK48M_CLKSEL_PHASE4;
	hal_mmci_run(false);
	CHECK_INT(osc & PHASE4, PHASE4);
	hal_mmci_run(true);
	CHECK_INT(phase_waits, 2);
	CHECK(MCI_CLOCK & MCI_CLOCK_ENABLE);
	return check_result("MMCI phase-4 startup");
}
