/* SPDX-License-Identifier: MIT */
/*
 * PLL and clock domains (doc/hw/clocks.md). The frequency formulas follow the bsp's lib/cpu.c
 * (MIT, pmb887x-dev, Copyright (c) 2016-2026).
 */
#include <stdint.h>

#include <pmb887x.h>
#include <hal/boot.h>
#include <hal/clock.h>
#include <hal/os.h>

#include "boot-internal.h"

#define OSC_HZ 26000000u

/* The BSP USB example's 104 MHz PLL. Set it once from SRAM before
 * switching the CPU and memory buses to it (doc/hw/usb.md). */
#define PLL_NDIV 7
#define PLL_MDIV 1

/* Stock phases. USB changes phase 4 under the card lock. */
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
	hal_irqstate_t state = hal_irq_save();
	uint32_t con2 = CGU_CON2 & ~CGU_CON2_MS_CLKSEL;

	CGU_CON2 = con2 | (on ? CGU_CON2_MS_CLKSEL_PLL : CGU_CON2_MS_CLKSEL_CLK_IN);
	hal_irq_restore(state);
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

/* Phase shifter n's setting (CGU_CON0): PLL x 12 / (K1 x 6 + K2), powered or not. */
static uint32_t phase_set_hz(unsigned n) {
	uint32_t config = (CGU_CON0 >> ((n - 1) * CGU_CON0_PHASE2_CONFIG_SHIFT)) & 0xFF;
	uint32_t k1 = (config & CGU_CON0_PHASE1_K1) >> CGU_CON0_PHASE1_K1_SHIFT;
	uint32_t k2 = config & CGU_CON0_PHASE1_K2;
	uint32_t divider = k1 * 6 + k2;

	return divider ? (uint32_t)((uint64_t)pll_core_hz() * 12 / divider) : 0;
}

/* Phase shifter n (1-4): its setting, or the PLL output while bypassed. */
static uint32_t phase_hz(unsigned n) {
	uint32_t osc = CGU_OSC;

	if ((osc & (CGU_OSC_PHASE1_BYPASS_N << (n - 1))) == 0)
		return pll_hz();
	if ((osc & (CGU_OSC_PHASE1_POWER_UP << (n - 1))) == 0)
		return 0;
	return phase_set_hz(n);
}

uint32_t hal_clock_ahb_hz(void) {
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

static uint32_t cpu_div(uint32_t con2) {
	return (con2 & CGU_CON2_CPU_DIV_EN) ? ((con2 & CGU_CON2_CPU_DIV) >> CGU_CON2_CPU_DIV_SHIFT) + 1 : 1;
}

uint32_t hal_clock_cpu_hz(void) {
	return hal_clock_ahb_hz() / cpu_div(CGU_CON2);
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

/* SGOLD flash images: hal/src/boot/sgold.c has the PMB8875's waits and running clock. */
#if !defined(FW89_SGOLD_FULL) || defined(FW89_RAMBOOT)
#define PSR_IF (BIT(7) | BIT(6))

/*
 * clocks.md facts 13-15, the stock's idle switch: write buffer drained, SDRAM into self-refresh;
 * CON2 (EBU on the AHB, CPU / 4) then CON1 (AHB on the oscillator); wait for interrupt; CON1 and
 * CON2 back, self-refresh exit. One asm block from SRAM: nothing between entry and exit may touch
 * SDRAM (the page tables are in SRAM too).
 */
HAL_RAMFUNC static void wait_6m5(uint32_t con1, uint32_t con2, uint32_t times[2]) {
	uint32_t con1_low = (con1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_BYPASS;
	uint32_t con2_low = con2 | CGU_CON2_CPU_DIV_EN | CGU_CON2_CPU_DIV | CGU_CON2_EBU_CLKSEL_AHB;
	uint32_t t1, t2, tmp;

	__asm__ volatile("mov %[tmp], #0\n\t"
	                 "mcr p15, 0, %[tmp], c7, c10, 4\n\t"
	                 "nop\n\t"
	                 "nop\n\t"
	                 "nop\n\t"
	                 "ldr %[tmp], [%[ref]]\n\t"
	                 "orr %[tmp], %[tmp], %[en]\n\t"
	                 "str %[tmp], [%[ref]]\n"
	                 "1:\tldr %[tmp], [%[ref]]\n\t"
	                 "tst %[tmp], %[en_st]\n\t"
	                 "beq 1b\n\t"
	                 "bic %[tmp], %[tmp], %[en]\n\t"
	                 "str %[tmp], [%[ref]]\n\t"
	                 "str %[con2_low], [%[con2_reg]]\n\t"
	                 "str %[con1_low], [%[con1_reg]]\n\t"
	                 "ldr %[t1], [%[stm]]\n\t"
	                 "mov %[tmp], #0\n\t"
	                 "mcr p15, 0, %[tmp], c7, c10, 4\n\t"
	                 "mcr p15, 0, %[tmp], c7, c0, 4\n\t"
	                 "ldr %[t2], [%[stm]]\n\t"
	                 "str %[con1], [%[con1_reg]]\n\t"
	                 "str %[con2], [%[con2_reg]]\n\t"
	                 "ldr %[tmp], [%[ref]]\n\t"
	                 "orr %[tmp], %[tmp], %[ex]\n\t"
	                 "str %[tmp], [%[ref]]\n"
	                 "2:\tldr %[tmp], [%[ref]]\n\t"
	                 "tst %[tmp], %[ex_st]\n\t"
	                 "beq 2b\n\t"
	                 "bic %[tmp], %[tmp], %[ex]\n\t"
	                 "str %[tmp], [%[ref]]"
	        : [t1] "=&r"(t1), [t2] "=&r"(t2), [tmp] "=&r"(tmp)
	        : [ref] "r"(&EBU_SDRMREF(0)), [con1_reg] "r"(&CGU_CON1), [con2_reg] "r"(&CGU_CON2),
	        [stm] "r"(&STM_TIM0), [con1] "r"(con1), [con2] "r"(con2), [con1_low] "r"(con1_low),
	        [con2_low] "r"(con2_low), [en] "I"(EBU_SDRMREF_SELFREN),
	        [en_st] "I"(EBU_SDRMREF_SELFRENST), [ex] "I"(EBU_SDRMREF_SELFREX),
	        [ex_st] "I"(EBU_SDRMREF_SELFREXST)
	        : "cc", "memory");
	times[0] = t1;
	times[1] = t2;
}

/* The CPU divider alone (clocks.md fact 16), or a plain wait when con2_low is con2. */
static void wait_divided(uint32_t con2, uint32_t con2_low, uint32_t times[2]) {
	uint32_t t1, t2, tmp;

	__asm__ volatile("str %[con2_low], [%[con2_reg]]\n\t"
	                 "ldr %[t1], [%[stm]]\n\t"
	                 "mov %[tmp], #0\n\t"
	                 "mcr p15, 0, %[tmp], c7, c10, 4\n\t"
	                 "mcr p15, 0, %[tmp], c7, c0, 4\n\t"
	                 "ldr %[t2], [%[stm]]\n\t"
	                 "str %[con2], [%[con2_reg]]"
	        : [t1] "=&r"(t1), [t2] "=&r"(t2), [tmp] "=&r"(tmp)
	        : [con2_reg] "r"(&CGU_CON2), [stm] "r"(&STM_TIM0), [con2] "r"(con2),
	        [con2_low] "r"(con2_low)
	        : "memory");
	times[0] = t1;
	times[1] = t2;
}

static uint32_t cpu_divided(uint32_t con2, uint32_t div) {
	con2 &= ~(CGU_CON2_CPU_DIV | CGU_CON2_CPU_DIV_EN);
	return div > 1 ? con2 | CGU_CON2_CPU_DIV_EN | ((div - 1) << CGU_CON2_CPU_DIV_SHIFT) : con2;
}

static bool ahb_on_phase2(uint32_t con1) {
	return (con1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PHASE2;
}

/* The levels' nominal clocks in MHz; the AHB runs at 208 (PHASE2) or 104 (the PLL). */
static const uint16_t level_mhz[HAL_CLOCK_LEVELS] = {6, 52, 104, 208};

static uint32_t ahb_mhz(uint32_t con1) {
	return ahb_on_phase2(con1) ? 208 : 104;
}

static enum hal_clock_level level_of(uint32_t mhz) {
	return mhz >= 208 ? HAL_CLOCK_208M : mhz >= 104 ? HAL_CLOCK_104M : HAL_CLOCK_52M;
}

void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out) {
	uint32_t psr, times[2];

	__asm__ volatile("mrs %0, cpsr" : "=r"(psr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr | PSR_IF) : "memory");

	uint32_t con1 = CGU_CON1, con2 = CGU_CON2;
	/* SDRAM can't self-refresh under a running DMA transfer (clocks.md, "Idle"). */
	if (level == HAL_CLOCK_6M5 && DMAC_EN_CHAN != 0)
		level = HAL_CLOCK_52M;
	uint32_t t0 = STM_TIM0;
	if (level == HAL_CLOCK_6M5) {
		wait_6m5(con1, con2, times);
	} else {
		/* The divider for the level on this AHB, never below the running clock's own. */
		uint32_t mhz = level_mhz[level < HAL_CLOCK_LEVELS ? level : HAL_CLOCK_208M];
		uint32_t div = ahb_mhz(con1) / mhz;

		if (div < cpu_div(con2))
			div = cpu_div(con2);
		level = level_of(ahb_mhz(con1) / div);
		wait_divided(con2, div == cpu_div(con2) ? con2 : cpu_divided(con2, div), times);
	}
	uint32_t t3 = STM_TIM0;

	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr) : "memory");
	if (out) {
		out->level = level;
		out->down_us = times[0] - t0;
		out->wait_us = times[1] - times[0];
		out->up_us = t3 - times[1];
	}
}

/* CGU_CON2's CPU divider and EBU source, the fields the stock's switches rewrite (0x1370). */
#define CON2_CPU_EBU (CGU_CON2_CPU_DIV_EN | CGU_CON2_CPU_DIV | CGU_CON2_EBU_CLKSEL)
#define OSC_PHASE2   (CGU_OSC_PHASE2_POWER_UP | CGU_OSC_PHASE2_BYPASS_N)

/*
 * clocks.md facts 23-24, the stock EL71's clock_select_cpu_208mhz and clock_select_cpu_104mhz in
 * the stock's order, from SRAM for the EBU's clock handshakes. The EBU stays at 104 MHz: on the PLL
 * at 208, on the AHB (the PLL) at 104.
 */
HAL_RAMFUNC static void run_switch(bool to_208) {
	if (to_208) {
		if ((CGU_OSC & OSC_PHASE2) == 0) {
			CGU_OSC |= OSC_PHASE2;
			/* The stock's PLL_Enable waits one STM tick for the new output. */
			uint32_t t = STM_TIM0;
			while (STM_TIM0 - t < 2)
				;
		}
		/* The stock's 0x120: the EBU on the PLL, CPU_DIV 1 with the divider off. */
		CGU_CON2 = (CGU_CON2 & ~CON2_CPU_EBU) | CGU_CON2_EBU_CLKSEL_PLL |
		           (1u << CGU_CON2_CPU_DIV_SHIFT);
		SCU_EBUCLC2 |= EBUCLC2_REQUEST;
		while ((SCU_EBUCLC2 & EBUCLC2_READY) == 0)
			;
		CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PHASE2;
		return;
	}
	CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PLL;
	SCU_EBUCLC2 &= ~EBUCLC2_REQUEST;
	while ((SCU_EBUCLC2 & EBUCLC2_READY) == 0)
		;
	CGU_CON2 = (CGU_CON2 & ~CON2_CPU_EBU) | CGU_CON2_EBU_CLKSEL_AHB;
	CGU_OSC &= ~OSC_PHASE2;
	/* The stock lets go of its EBUCLC1 user and takes it again: SDCMSEL set, then cleared. */
	for (int set = 1; set >= 0; set--) {
		SCU_EBUCLC1 |= EBUCLC1_REQUEST;
		while ((SCU_EBUCLC1 & EBUCLC1_READY) == 0)
			;
		if (set)
			EBU_CON |= EBU_CON_SDCMSEL;
		else
			EBU_CON &= ~EBU_CON_SDCMSEL;
		SCU_EBUCLC1 = 0;
	}
}

bool hal_clock_run(enum hal_clock_level level) {
	uint32_t psr;

	__asm__ volatile("mrs %0, cpsr" : "=r"(psr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr | PSR_IF) : "memory");
	bool at_208 = ahb_on_phase2(CGU_CON1);

	if (level == HAL_CLOCK_208M) {
		if (!at_208)
			run_switch(true);
	} else {
		if (at_208)
			run_switch(false);
		/* 52 MHz: the PLL's 104 halved, the stock S75's light idle value (clocks.md fact 16). */
		CGU_CON2 = cpu_divided(CGU_CON2, level == HAL_CLOCK_104M ? 1 : 2);
	}
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr) : "memory");
	return true;
}

uint32_t hal_clock_run_fault(void) {
	return 0;
}

void hal_clock_run_bus(struct hal_clock_bus *now, struct hal_clock_bus *at_switch) {
	if (now)
		*now = (struct hal_clock_bus){0};
	if (at_switch)
		*at_switch = (struct hal_clock_bus){0};
}

#endif

/* subs, 14 single-cycle movs and a taken branch (3 cycles on the ARM9EJ-S): 18 cycles. */
#define LOOP_CYCLES 18u
#define LOOP_COUNT  20000u
#define LINE_BYTES  32u

static uint32_t loop_us(uint32_t count) {
	uint32_t t0 = STM_TIM0;

	__asm__ volatile(".balign 32\n"
	                 "1:\tsubs %0, %0, #1\n\t"
	                 ".rept 14\n\t"
	                 "mov r0, r0\n\t"
	                 ".endr\n\t"
	                 "bne 1b"
	                 : "+r"(count)
	                 :
	                 : "cc");
	return STM_TIM0 - t0;
}

static uint32_t line_ns(uintptr_t at, uint32_t bytes) {
	uint32_t t0 = STM_TIM0;

	for (uint32_t off = 0; off < bytes; off += LINE_BYTES)
		(void)*(const volatile uint32_t *)(at + off);
	uint32_t us = STM_TIM0 - t0;
	return (uint32_t)((uint64_t)us * 1000 * LINE_BYTES / bytes);
}

void hal_clock_measure(uintptr_t flash, uintptr_t sdram, uint32_t bytes,
                       struct hal_clock_measured *out) {
	loop_us(LOOP_COUNT / 16);
	uint32_t us = loop_us(LOOP_COUNT);

	out->cpu_khz = us ? (uint32_t)((uint64_t)LOOP_CYCLES * LOOP_COUNT * 1000 / us) : 0;
	out->flash_line_ns = line_ns(flash, bytes);
	out->sdram_line_ns = line_ns(sdram, bytes);
}

uint32_t hal_clock_measure_cpu_khz(void) {
	hal_irqstate_t state = hal_irq_save();

	loop_us(LOOP_COUNT / 16);
	uint32_t us = loop_us(LOOP_COUNT);
	hal_irq_restore(state);
	return us ? (uint32_t)((uint64_t)LOOP_CYCLES * LOOP_COUNT * 1000 / us) : 0;
}

#if !defined(FW89_SGOLD_FULL) || defined(FW89_RAMBOOT)
uint32_t hal_clock_level_hz(enum hal_clock_level level) {
	switch (level) {
		case HAL_CLOCK_6M5:
			return OSC_HZ / 4;
		case HAL_CLOCK_52M:
			return pll_core_hz() / 2;
		case HAL_CLOCK_104M:
			return pll_core_hz();
		default:
			return phase_set_hz(2);
	}
}
#endif
