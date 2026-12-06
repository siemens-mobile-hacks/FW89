/* SPDX-License-Identifier: MIT */
/*
 * System tick and delays (doc/architecture.md section 5, step 5; doc/hw/timers.md).
 *
 * The tick is GPTU0 timer T2A counting the 26 MHz FPI2 clock up from a reload value; each
 * overflow reloads it and raises service request 6 (the bsp's validated unit/gptu sequence). STM,
 * the free-running 1 MHz counter hal_boot_early() starts, is the clock source for delays. The
 * tick serves the PMIC watchdog; with CONFIG_FW89_WATCHDOG only while the watchdog thread's lease
 * runs (platform/watchdog.h), and the boot gets a first lease here.
 */
#include <nuttx/config.h>

#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/watchdog.h>
#include <pmb887x.h>

#include "arm_internal.h"
#include "chip.h"

#define TICK_COUNTS ((uint32_t)((uint64_t)CONFIG_PMB887X_GPTU_HZ * CONFIG_USEC_PER_TICK / 1000000))
#define TICK_SRC    6
#define TICK_IRQ    VIC_GPTU0_SRC6_IRQ
/* T2RCCON mode of the bsp's unit/gptu/interrupts.c: reload from T2RC0 on overflow. */
#define T2A_RELOAD_ON_OVERFLOW 6

_Static_assert(TICK_COUNTS > 0, "tick too short for the GPTU clock");
_Static_assert(CONFIG_USEC_PER_TICK * 2 < HAL_PMIC_WDT_MAX_US - HAL_PMIC_WDT_PERIOD_US,
        "the tick must serve the PMIC watchdog often enough");

static int tick_isr(int irq, void *context, void *arg) {
	UNUSED(irq);
	UNUSED(context);
	UNUSED(arg);

	GPTU_SRC(GPTU0, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	hal_pmic_wdt_poll();
	pmb887x_fiq_report();
	nxsched_process_timer();
	return OK;
}

void up_timer_initialize(void) {
	uint32_t reload = 0u - TICK_COUNTS;

	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T012RUN(GPTU0) = 0;
	GPTU_T2CON(GPTU0) = 0;
	GPTU_T2RCCON(GPTU0) = T2A_RELOAD_ON_OVERFLOW << GPTU_T2RCCON_T2AMRC0_SHIFT;
	GPTU_T2RC0(GPTU0) = reload;
	GPTU_T2(GPTU0) = reload;
	GPTU_SRSEL(GPTU0) = GPTU_SRSEL_SSR6_OUV_T2A;
	GPTU_SRC(GPTU0, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;

	irq_attach(TICK_IRQ, tick_isr, NULL);
	up_enable_irq(TICK_IRQ);
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR;
#ifdef CONFIG_FW89_WATCHDOG
	hal_pmic_wdt_lease(WATCHDOG_BOOT_LEASE_MS * 1000u);
#endif
}

void up_udelay(useconds_t microseconds) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start <= microseconds)
		;
}
