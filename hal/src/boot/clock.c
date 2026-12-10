/* SPDX-License-Identifier: MIT */
/*
 * PLL and clock domains (doc/hw/clocks.md). The frequency formulas follow the bsp's lib/cpu.c
 * (MIT, pmb887x-dev, Copyright (c) 2016-2026).
 */
#include <stdint.h>

#include <pmb887x.h>
#include <hal/boot.h>

#include "boot-internal.h"

#define OSC_HZ 26000000u

/* PLL 26 MHz x (NDIV + 1) / (MDIV + 1) = 104 MHz. */
#define PLL_NDIV 3
#define PLL_MDIV 0

/* Phase shifters as the stock sets them (clocks.md fact 3); they stay powered down. */
#define PHASE(n, k1, k2) \
	((((k1) << CGU_CON0_PHASE1_K1_SHIFT) | (k2)) << ((n - 1) * CGU_CON0_PHASE2_CONFIG_SHIFT))
#define CON0_PHASES (PHASE(1, 1, 3) | PHASE(2, 1, 0) | PHASE(3, 4, 0) | PHASE(4, 2, 1))
_Static_assert(CON0_PHASES == 0x1120080B, "the stock's CGU_CON0");

#define EBUCLC1_REQUEST BIT(0)
#define EBUCLC1_READY   BIT(4)
#define EBU_CON_SDCMSEL BIT(26)

/*
 * clocks.md "Sequence" steps 1-7, 9, 10 and 12. Step 8 (CLK48M off) and step 11 (DMA clock off)
 * are left out on purpose: FW89 keeps both clocks (clocks.md "For FW89"). Step 14 (STM) is done
 * earlier by hal_stm_init().
 */
HAL_RAMFUNC void hal_boot_clocks(void) {
	uint32_t osc = (PLL_NDIV << CGU_OSC_NDIV_SHIFT) | (PLL_MDIV << CGU_OSC_MDIV_SHIFT);

	CGU_OSC = osc;
	CGU_CON0 = CON0_PHASES;
	CGU_OSC = osc | CGU_OSC_PLL_POWER_UP;
	while ((CGU_STAT & CGU_STAT_LOCK) == 0)
		;
	CGU_OSC = osc | CGU_OSC_PLL_POWER_UP | CGU_OSC_PLL_BYPASS_N;

	CGU_CON1 = CGU_CON1_AHB_CLKSEL_PLL;
	CGU_CON2 = CGU_CON2_EBU_CLKSEL_AHB;

	SCU_EBUCLC1 |= EBUCLC1_REQUEST;
	while ((SCU_EBUCLC1 & EBUCLC1_READY) == 0)
		;
	EBU_CON &= ~EBU_CON_SDCMSEL;
	SCU_EBUCLC1 = 0;

	CGU_CON3 = CGU_CON3_MMCI_CLKSEL_DISABLE;
	CGU_CON3 = CGU_CON3_MMCI_CLKSEL_DISABLE | CGU_CON3_AHB_PER_CLKSEL_PLL_DIV_2;
	CGU_CON1 = CGU_CON1_AHB_CLKSEL_PLL | CGU_CON1_FPI1_CLKSEL_PLL_DIV_2;
	CGU_CON1 = CGU_CON1_AHB_CLKSEL_PLL | CGU_CON1_FPI1_CLKSEL_PLL_DIV_2 | CGU_CON1_FSYS_CLKSEL_PLL;
	CGU_CON2 = CGU_CON2_EBU_CLKSEL_AHB | CGU_CON2_AFC32K_EN;
}

#define EBUCLC2_REQUEST BIT(0)
#define EBUCLC2_READY   BIT(4)

/*
 * clocks.md fact 8, the stock EL71's and the bsp flasher89's 208 MHz mode: the EBU moves from the
 * AHB to the PLL's 104 MHz first (SDRAM in self-refresh around the handshake, as flasher89 does),
 * then the AHB and the CPU to PHASE2 (CON0_PHASES already sets it to 208 MHz). The peripheral
 * domains stay on PLL / 2.
 */
HAL_RAMFUNC void hal_boot_clock_208(void) {
	hal_boot_sdram_self_refresh(true);
	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_EBU_CLKSEL) | CGU_CON2_EBU_CLKSEL_PLL;
	SCU_EBUCLC2 |= EBUCLC2_REQUEST;
	while ((SCU_EBUCLC2 & EBUCLC2_READY) == 0)
		;
	hal_boot_sdram_self_refresh(false);
	CGU_OSC |= CGU_OSC_PHASE2_POWER_UP | CGU_OSC_PHASE2_BYPASS_N;
	CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PHASE2;
}

void hal_clock_ms_pll(bool on) {
	/* The mixed-signal domain from the PLL (104 MHz, not the AHB's 208): the DSP's modulator clocks one symbol out
	 * every 384 MS cycles (emulator MODULATOR_MS_CYCLES_PER_WORD), so 270.833 ksymbol/s needs
	 * the PLL; the stock's 208 MHz mode selects it (clocks.md fact 8). */
	uint32_t con2 = CGU_CON2 & ~CGU_CON2_MS_CLKSEL;

	CGU_CON2 = con2 | (on ? CGU_CON2_MS_CLKSEL_PLL : CGU_CON2_MS_CLKSEL_CLK_IN);
}

static uint32_t pll_core_hz(void) {
	uint32_t osc = CGU_OSC;
	uint32_t ndiv = (osc & CGU_OSC_NDIV) >> CGU_OSC_NDIV_SHIFT;
	uint32_t mdiv = (osc & CGU_OSC_MDIV) >> CGU_OSC_MDIV_SHIFT;

	if ((osc & CGU_OSC_PLL_POWER_UP) == 0 || (CGU_STAT & CGU_STAT_LOCK) == 0)
		return 0;
	return OSC_HZ / (mdiv + 1) * (ndiv + 1);
}

static uint32_t pll_hz(void) {
	return (CGU_OSC & CGU_OSC_PLL_BYPASS_N) ? pll_core_hz() : OSC_HZ;
}

/* Phase shifter n (1-4): PLL x 12 / (K1 x 6 + K2), or the PLL output while bypassed. */
static uint32_t phase_hz(unsigned n) {
	uint32_t osc = CGU_OSC;
	uint32_t config = (CGU_CON0 >> ((n - 1) * CGU_CON0_PHASE2_CONFIG_SHIFT)) & 0xFF;
	uint32_t k1 = (config & CGU_CON0_PHASE1_K1) >> CGU_CON0_PHASE1_K1_SHIFT;
	uint32_t k2 = config & CGU_CON0_PHASE1_K2;
	uint32_t divider = k1 * 6 + k2;

	if ((osc & (CGU_OSC_PHASE1_BYPASS_N << (n - 1))) == 0)
		return pll_hz();
	if ((osc & (CGU_OSC_PHASE1_POWER_UP << (n - 1))) == 0 || divider == 0)
		return 0;
	return (uint32_t)((uint64_t)pll_core_hz() * 12 / divider);
}

static uint32_t ahb_hz(void) {
	switch (CGU_CON1 & CGU_CON1_AHB_CLKSEL) {
		case CGU_CON1_AHB_CLKSEL_BYPASS:
			return OSC_HZ;
		case CGU_CON1_AHB_CLKSEL_PLL:
			return pll_hz();
		case CGU_CON1_AHB_CLKSEL_PHASE1:
			return phase_hz(1);
		case CGU_CON1_AHB_CLKSEL_PHASE2:
			return phase_hz(2);
		case CGU_CON1_AHB_CLKSEL_PHASE3:
			return phase_hz(3);
		case CGU_CON1_AHB_CLKSEL_PHASE4:
			return phase_hz(4);
		default:
			return 0;
	}
}

uint32_t hal_clock_cpu_hz(void) {
	uint32_t con2 = CGU_CON2;

	if ((con2 & CGU_CON2_CPU_DIV_EN) == 0)
		return ahb_hz();
	return ahb_hz() / (((con2 & CGU_CON2_CPU_DIV) >> CGU_CON2_CPU_DIV_SHIFT) + 1);
}

uint32_t hal_clock_fpi1_hz(void) {
	uint32_t con1 = CGU_CON1;

	switch (con1 & CGU_CON1_FPI1_CLKSEL) {
		case CGU_CON1_FPI1_CLKSEL_OSC:
			return OSC_HZ;
		case CGU_CON1_FPI1_CLKSEL_CLK32K:
			return 32768;
		case CGU_CON1_FPI1_CLKSEL_PLL_DIV_2:
			return (pll_hz() / 2) >> ((con1 & CGU_CON1_FPI1_CLKDIV) >> CGU_CON1_FPI1_CLKDIV_SHIFT);
		default:
			return 0;
	}
}
