/* SPDX-License-Identifier: MIT */
/*
 * SCU watchdog switch-off and the PMIC window watchdog (doc/hw/watchdog.md).
 * The SCU access sequence follows the bsp's lib/wdt.c (MIT, pmb887x-dev, Copyright (c)
 * 2016-2026).
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "boot-internal.h"

_Static_assert(HAL_PMIC_WDT_PERIOD_US >= HAL_PMIC_WDT_MIN_US, "toggles would come too soon");
_Static_assert(HAL_PMIC_WDT_PERIOD_US < HAL_PMIC_WDT_MAX_US, "toggles would come too late");

/*
 * Password access (watchdog.md fact 4). con0_kept holds WDTREL, WDTPW and the current ENDINIT.
 * Until the modify access follows, the counter runs from 0xFFFC: IRQ and FIQ must stay masked.
 */
static void scu_wdt_password(uint32_t con0_kept) {
	SCU_WDTCON0 = con0_kept | SCU_WDTCON0_WDTHPW1 |
	              (SCU_WDTCON1 & (SCU_WDTCON1_WDTIR | SCU_WDTCON1_WDTDR));
}

static void scu_wdt_modify(uint32_t rel_pw, bool endinit) {
	SCU_WDTCON0 =
	        rel_pw | SCU_WDTCON0_WDTHPW1 | SCU_WDTCON0_WDTLCK | (endinit ? SCU_WDTCON0_ENDINIT : 0);
}

/* Fact 6: the stock firmware's and the bsp's sequence; IRQ and FIQ are masked since head.S. */
bool hal_scu_wdt_disable(void) {
	uint32_t con0 = SCU_WDTCON0;
	uint32_t rel_pw = con0 & (SCU_WDTCON0_WDTREL | SCU_WDTCON0_WDTPW);

	scu_wdt_password(rel_pw | (con0 & SCU_WDTCON0_ENDINIT));
	scu_wdt_modify(rel_pw, false);
	SCU_WDTCON1 = SCU_WDTCON1_WDTDR;
	scu_wdt_password(rel_pw);
	scu_wdt_modify(rel_pw, true);
	return (SCU_WDT_SR & SCU_WDT_SR_WDTDS) != 0;
}

/*
 * The watchdog state is used from hal_boot_early() on, before .bss is cleared and while SDRAM is
 * not set up yet, so it lives in SRAM and hal_pmic_wdt_start() initialises it.
 */
static uint32_t wadog_last_us HAL_SRAM_NOINIT;
static uint32_t lease_until_us HAL_SRAM_NOINIT;
static bool leased HAL_SRAM_NOINIT;
static bool stopped HAL_SRAM_NOINIT;
static bool served HAL_SRAM_NOINIT;
static bool last_leased HAL_SRAM_NOINIT;
static bool ran_out HAL_SRAM_NOINIT;

/* Software-controlled output with bit 11 set, as the stock firmware drives it (fact 14). */
#define WADOG_PIN_OUT (GPIO_PS_MANUAL | GPIO_DIR_OUT | BIT(11))

static void toggle(uint32_t now);

/* --- The stock's restart (watchdog.md facts 24-33) ----------------------------------------- */

/* Fact 31: the stock's restart record in SRAM (0x81000 on PMB8876 revisions above 0x10). */
#define RECORD_SRAM     0x00080000u
#define RECORD_SRAM_NEW 0x00081000u
#define RECORD_BYTES    7u

uint32_t hal_reset_status(void) {
	return SCU_RST_SR;
}

/* Lost with the power, kept through the reset. The stock's own place is FW89's page table. */
#define RESTARTED 0x52535431u
static volatile uint32_t restart_mark[2] HAL_SRAM_NOINIT;

bool hal_was_restarted(void) {
	static bool known, was;
	if (!known) {
		was = restart_mark[0] == RESTARTED && restart_mark[1] == ~RESTARTED;
		restart_mark[0] = 0;
		known = true;
	}
	return was;
}

/* The restart (hal/wdt.h hal_scu_reset). A RAM boot on SGOLD switches off instead. */
#if defined(__arm__) && (!defined(FW89_SGOLD_ONLY) || !defined(FW89_RAMBOOT))
#ifdef FW89_SGOLD_ONLY
#define RESET_VIC_SOURCES 123u /* the PMB8875's */
#else
#define RESET_VIC_SOURCES VIC_IRQ_COUNT
#endif

static void wadog_wait_min(void) {
	while (hal_stm_us() - wadog_last_us < HAL_PMIC_WDT_MIN_US)
		;
}

/* Fact 28: the pin ends low, its last edge at least the window's minimum before the reset. */
static void wadog_hand_over(void) {
	if (hal_stm_us() - wadog_last_us >= HAL_PMIC_WDT_MIN_US)
		toggle(hal_stm_us());
	wadog_wait_min();
	if (GPIO_PIN(FW89_GPIO_PM_WADOG) & GPIO_DATA) {
		toggle(hal_stm_us());
		wadog_wait_min();
	}
	stopped = true;
}

/* Every clock back on the 26 MHz oscillator: fact 30, and on SGOLD sgold-s66-power.md "Restart". */
static HAL_RAMFUNC void reset_clocks(void) {
#ifdef FW89_SGOLD_ONLY
	/* The stocks come here at 104 MHz on the PLL; FW89's 208 MHz goes back there first. */
	if ((CGU_CON1 & CGU_CON1_AHB_CLKSEL) == CGU_CON1_AHB_CLKSEL_PHASE2)
		CGU_CON1 = (CGU_CON1 & ~CGU_CON1_AHB_CLKSEL) | CGU_CON1_AHB_CLKSEL_PLL;
	CGU_OSC = 0x01070001;
	CGU_CON0 = 0x22000012;
	CGU_CON1 = 0;
	CGU_CON2 = 0;
#else
	CGU_CON1 = 0;
	CGU_CON2 = 0;
	CGU_CON3 = 0;
#endif
}

/*
 * Fact 27's cache and MMU steps, then facts 29-30 and 24. Runs from SRAM: the flash timing and
 * the EBU clock change under it, and the MMU maps everything one to one (pmb887x_mmu.c).
 */
static HAL_RAMFUNC __attribute__((noreturn)) void reset_from_sram(uint32_t busap,
                                                                  uintptr_t last_record) {
	uint32_t sctlr;

	__asm__ volatile("1: mrc p15, 0, APSR_nzcv, c7, c14, 3\n"
	                 "   bne 1b\n"
	                 "   mov %0, #0\n"
	                 "   mcr p15, 0, %0, c7, c10, 4\n"
	                 "   mrc p15, 0, %0, c1, c0, 0\n"
	                 "   bic %0, %0, #0x4\n"
	                 "   mcr p15, 0, %0, c1, c0, 0\n"
	                 "   bic %0, %0, #0x1000\n"
	                 "   mcr p15, 0, %0, c1, c0, 0\n"
	                 "   bic %0, %0, #0x1\n"
	                 "   mcr p15, 0, %0, c1, c0, 0\n"
#ifdef FW89_SGOLD_ONLY /* the DTCM off, whose memory FW89 uses */
	                 "   mrc p15, 0, %0, c9, c1, 0\n"
	                 "   bic %0, %0, #0x1\n"
	                 "   mcr p15, 0, %0, c9, c1, 0\n"
#endif
	                 : "=&r"(sctlr)
	                 :
	                 : "cc", "memory");

	for (unsigned i = 0; i < RECORD_BYTES; i++) {
		((volatile uint8_t *)RECORD_SRAM)[i] = 0;
		((volatile uint8_t *)RECORD_SRAM_NEW)[i] = 0;
	}
	for (uintptr_t slot = RECORD_SRAM; slot <= last_record; slot += RECORD_SRAM_NEW - RECORD_SRAM) {
		/* Facts 32-33: END is up. Use stock's cold default as the previous mode,
		 * request normal mode with the restart flag and a zero argument. */
		volatile uint8_t *record = (volatile uint8_t *)slot;
		const uint32_t payload = 1u | (0x12u << 7) | (1u << 14);
		record[3] = (uint8_t)payload;
		record[4] = (uint8_t)(payload >> 8);
		record[5] = (uint8_t)(payload >> 16);
		record[6] = (uint8_t)(payload ^ (payload >> 8) ^ (payload >> 16));
		record[0] = 1;
		record[1] = 4;
		record[2] = 1 ^ 4;
	}

	hal_boot_ebu_restart(busap);
	reset_clocks();

	uint32_t con0 = SCU_WDTCON0;
	uint32_t rel_pw = con0 & (SCU_WDTCON0_WDTREL | SCU_WDTCON0_WDTPW);

	SCU_WDTCON0 = rel_pw | (con0 & SCU_WDTCON0_ENDINIT) | SCU_WDTCON0_WDTHPW1 |
	              (SCU_WDTCON1 & (SCU_WDTCON1_WDTIR | SCU_WDTCON1_WDTDR));
	SCU_WDTCON0 = rel_pw | SCU_WDTCON0_WDTHPW1 | SCU_WDTCON0_WDTLCK;
	SCU_BOOT_FLAG = 0;
	SCU_RST_CON = 0;
	for (;;)
		;
}

uint32_t hal_reset_record(void) {
#ifdef FW89_RAMBOOT
	if (fw89_board_is(FW89_PHONE_S68))
		return RECORD_SRAM;
	if (fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71) ||
	        fw89_board_is(FW89_PHONE_C81))
		return RECORD_SRAM_NEW;
#endif
	return 0;
}

void hal_scu_reset(void) {
#ifdef FW89_SGOLD_ONLY
	uint32_t busap = 0x88F21000; /* all 16 stocks' */
#else
	uint32_t busap = hal_boot_ebu_reset_busap();
#endif
	uintptr_t last_record = 0;
#if defined(FW89_UPDATER) && !defined(FW89_SGOLD_ONLY)
	extern uint32_t updater_reset_record; /* os/updater/main.c */
	last_record = updater_reset_record;
#elif defined(FW89_RAMBOOT)
	last_record = hal_reset_record();
#endif

	__asm__ volatile("mrs r0, cpsr\n"
	                 "orr r0, r0, #0xC0\n"
	                 "msr cpsr_c, r0\n"
	                 :
	                 :
	                 : "r0", "memory");
	for (unsigned n = 0; n < RESET_VIC_SOURCES; n++)
		VIC_CON(n) = 0;
	wadog_hand_over();
	restart_mark[0] = RESTARTED;
	restart_mark[1] = ~RESTARTED;
	reset_from_sram(busap, last_record);
}
#endif

void hal_pmic_wdt_start(void) {
	GPIO_CLC = (1 << MOD_CLC_RMC_SHIFT) | MOD_CLC_EDIS;
	GPIO_PIN(FW89_GPIO_PM_WADOG) = WADOG_PIN_OUT | GPIO_DATA_LOW;
	GPIO_PIN(FW89_GPIO_PM_WADOG) = WADOG_PIN_OUT | GPIO_DATA_HIGH;
	wadog_last_us = hal_stm_us();
	leased = false;
	stopped = false;
	served = false;
	last_leased = false;
	ran_out = false;
}

/*
 * The preloader drives the pin as a software output and toggles it at least every 550 ms, also
 * while it checks the image before the jump (bsp lib/wdt.c, loaders/preloader). Rewriting the level
 * here could make a second edge inside the PMIC's minimum interval, so the level is kept and the
 * first toggle comes a whole period from now: at most 550 ms + HAL_PMIC_WDT_PERIOD_US after the
 * preloader's last one.
 */
void hal_pmic_wdt_take_over(void) {
	GPIO_CLC = (1 << MOD_CLC_RMC_SHIFT) | MOD_CLC_EDIS;
	GPIO_PIN(FW89_GPIO_PM_WADOG) = WADOG_PIN_OUT | (GPIO_PIN(FW89_GPIO_PM_WADOG) & GPIO_DATA);
	wadog_last_us = hal_stm_us();
	leased = false;
	stopped = false;
	served = false;
	last_leased = false;
	ran_out = false;
}

static void toggle(uint32_t now) {
	GPIO_PIN(FW89_GPIO_PM_WADOG) ^= GPIO_DATA;
	wadog_last_us = now;
}

bool hal_pmic_wdt_poll(void) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t now = hal_stm_us();
	bool done = false;

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (!stopped && now - wadog_last_us >= HAL_PMIC_WDT_PERIOD_US) {
		toggle(now);
		done = true;
	}
	hal_irq_restore(irq);
	return done;
}

bool hal_pmic_wdt_serve(void) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t now = hal_stm_us();
	bool done = false;

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (!stopped && now - wadog_last_us >= HAL_PMIC_WDT_MIN_US) {
		toggle(now);
		served = done = true;
	}
	hal_irq_restore(irq);
	return done;
}

/* The last OS tick (10 ms) inside the stock's 2.2 s: how much longer the PMIC waits isn't known
   (watchdog.md fact 21). A sleep's own toggle makes the check's next one too soon, and the one
   after it 2.18 s later. */
#define LATE_US (HAL_PMIC_WDT_MAX_US - 10000u)

bool hal_pmic_wdt_tick(void) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t now = hal_stm_us();

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (!stopped && now - wadog_last_us >= (served ? LATE_US : HAL_PMIC_WDT_PERIOD_US))
		toggle(now);
	bool out = ran_out;
	hal_irq_restore(irq);
	return out;
}

void hal_pmic_wdt_last_lease(uint32_t us) {
	hal_irqstate_t irq = hal_irq_save();

	if (!last_leased) {
		last_leased = true;
		stopped = false;
		leased = true;
		lease_until_us = hal_stm_us() + us;
	}
	hal_irq_restore(irq);
}

uint32_t hal_pmic_wdt_sleep_us(void) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t now = hal_stm_us();

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (!stopped && now - wadog_last_us >= HAL_PMIC_WDT_MIN_US)
		toggle(now);
	uint32_t since = now - wadog_last_us;
	int32_t lease = leased ? (int32_t)(lease_until_us - now) - (int32_t)HAL_PMIC_WDT_LEASE_MARGIN_US : INT32_MAX;
	hal_irq_restore(irq);
	if (stopped)
		return UINT32_MAX;
	uint32_t us = since < HAL_PMIC_WDT_MAX_US ? HAL_PMIC_WDT_MAX_US - since : 0;
	if (lease <= 0)
		return 0;
	return (uint32_t)lease < us ? (uint32_t)lease : us;
}

HAL_RAMFUNC bool hal_pmic_wdt_poll_sram(void) {
	uint32_t now = STM_TIM0 + hal_stm_offset_lo;

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (stopped || now - wadog_last_us < HAL_PMIC_WDT_PERIOD_US)
		return false;
	GPIO_PIN(FW89_GPIO_PM_WADOG) ^= GPIO_DATA;
	wadog_last_us = now;
	return true;
}

bool hal_pmic_wdt_lease(uint32_t us) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t now = hal_stm_us();

	if (!stopped && leased && (int32_t)(now - lease_until_us) >= 0)
		stopped = ran_out = true;
	if (!stopped) {
		leased = true;
		lease_until_us = now + us;
	}
	hal_irq_restore(irq);
	return !stopped;
}

void hal_pmic_wdt_stop(void) {
	hal_irqstate_t irq = hal_irq_save();

	stopped = true;
	hal_irq_restore(irq);
}

bool hal_pmic_wdt_stopped(void) {
	return stopped;
}

void hal_pmic_wdt_force_off(bool guarded) {
	(void)hal_irq_save();
#ifdef __arm__
	/* This loop is no hang for the tick's FIQ to report. */
	__asm__ volatile("mrs r0, cpsr\n"
	                 "orr r0, r0, #0x40\n"
	                 "msr cpsr_c, r0\n"
	                 :
	                 :
	                 : "r0", "memory");
#endif
	stopped = true;
	uint32_t now = hal_stm_us();
	if (guarded && now - wadog_last_us >= HAL_PMIC_WDT_MIN_US)
		toggle(now);
	for (;;) {
		now = hal_stm_us();
		if (now - wadog_last_us > HAL_PMIC_WDT_FORCE_OFF_US)
			toggle(now);
	}
}
