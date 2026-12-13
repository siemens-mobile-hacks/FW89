/* SPDX-License-Identifier: MIT */
/*
 * System tick and delays (doc/architecture.md section 5, step 6; doc/hw/timers.md).
 *
 * The tick interrupt is GPTU0 timer T2A counting up from a reload value; each overflow reloads it
 * and raises service request 6 (the bsp's unit/gptu sequence). Its rate isn't assumed: at start
 * GPTU0 is measured against STM, the free-running 1 MHz counter hal_boot_early() starts, and
 * NuttX's ticks follow STM, any number per interrupt (timers.md fact 11): on the owner's EL71 the
 * assumed 26 MHz made time run four times fast (fact 9). STM is also the clock source for delays.
 * The interrupt serves the PMIC watchdog; with CONFIG_FW89_WATCHDOG only while the watchdog
 * thread's lease runs (platform/watchdog.h), and the boot gets a first lease here.
 */
#include <nuttx/config.h>

#include <stdbool.h>
#include <stdint.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/watchdog.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>

#include "arm_internal.h"
#include "chip.h"
#include "tick_math.h"

#define TICK_SRC   6
#define TICK_IRQ   VIC_GPTU0_SRC6_IRQ
#define MEASURE_US 2000u
/* Reads of STM_TIM0 that must see it step: at 208 MHz well over the 1 µs a step takes. */
#define STM_STEP_SPINS 1000000u
/* Ticks after which the interrupt count is logged, while the boot still prints. */
#define REPORT_TICKS (1000000u / CONFIG_USEC_PER_TICK)
/* T2RCCON mode of the bsp's unit/gptu/interrupts.c: reload from T2RC0 on overflow. */
#define T2A_RELOAD_ON_OVERFLOW 6

_Static_assert(TICK_GPTU_MIN_HZ / 1000000u * CONFIG_USEC_PER_TICK > 0,
        "tick too short for the GPTU clock");
_Static_assert(
        CONFIG_USEC_PER_TICK <= UINT32_MAX / (TICK_GPTU_MAX_HZ / 1000000u), "tick too long for T2");
_Static_assert(CONFIG_USEC_PER_TICK * 2 < HAL_PMIC_WDT_MAX_US - HAL_PMIC_WDT_PERIOD_US,
        "the tick must serve the PMIC watchdog often enough");

static uint64_t next_tick_us;
static uint32_t tick_irqs, ticks;

static int tick_isr(int irq, void *context, void *arg) {
	UNUSED(irq);
	UNUSED(context);
	UNUSED(arg);

	GPTU_SRC(GPTU0, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	hal_pmic_wdt_poll();
	pmb887x_fiq_report();
	tick_irqs++;
	for (uint32_t due = tick_due(hal_stm_us64(), &next_tick_us, CONFIG_USEC_PER_TICK); due > 0;
	        due--) {
		nxsched_process_timer();
		if (++ticks == REPORT_TICKS)
			syslog(LOG_INFO, "tick: %u ticks in %u GPTU0 interrupts\n", (unsigned int)ticks,
			        (unsigned int)tick_irqs);
	}
	return OK;
}

/*
 * GPTU0 T2 counting freely for MEASURE_US of STM; interrupts are still off. Returns 0 if GPTU0
 * doesn't count, and sets *stm_stopped (and returns 0) if the STM doesn't, instead of waiting for
 * it forever. A stock that hands over leaves T2's input selection set (doc/hw/timers.md fact 12).
 */
static uint32_t measure_gptu_hz(bool *stm_stopped) {
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T012RUN(GPTU0) = 0;
	GPTU_T2CON(GPTU0) = 0;
	GPTU_T2RCCON(GPTU0) = 0;
	GPTU_T2AIS(GPTU0) = 0;
	GPTU_T2BIS(GPTU0) = 0;
	GPTU_T2ES(GPTU0) = 0;
	GPTU_T2(GPTU0) = 0;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR;

	uint32_t start = hal_stm_us(), now, spins = 0;
	while ((now = hal_stm_us()) == start) {
		if (++spins == STM_STEP_SPINS) {
			*stm_stopped = true;
			GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
			GPTU_T012RUN(GPTU0) = 0;
			return 0;
		}
	}
	uint32_t first = GPTU_T2(GPTU0);
	start = now;
	while ((now = hal_stm_us()) - start < MEASURE_US)
		;
	uint32_t counts = GPTU_T2(GPTU0) - first;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T012RUN(GPTU0) = 0;
	return tick_gptu_hz(counts, now - start);
}

void up_timer_initialize(void) {
	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	PMB887X_MARK("gptu0 on, measuring");
	bool stm_stopped = false;
	uint32_t hz = measure_gptu_hz(&stm_stopped);
	if (stm_stopped) {
		syslog(LOG_ERR,
		        "tick: the STM doesn't count (STM_CLC %08x, CGU_CON1 %08x), assuming GPTU0 %u Hz\n",
		        (unsigned int)STM_CLC, (unsigned int)CGU_CON1,
		        (unsigned int)CONFIG_PMB887X_GPTU_HZ);
		hz = CONFIG_PMB887X_GPTU_HZ;
	} else if (hz == 0) {
		syslog(LOG_ERR, "tick: GPTU0 not measurable against the STM, assuming %u Hz\n",
		        (unsigned int)CONFIG_PMB887X_GPTU_HZ);
		hz = CONFIG_PMB887X_GPTU_HZ;
	} else {
		syslog(LOG_INFO, "tick: GPTU0 %u Hz against the STM\n", (unsigned int)hz);
	}
	uint32_t reload = 0u - tick_counts(hz, CONFIG_USEC_PER_TICK);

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
	next_tick_us = hal_stm_us64() + CONFIG_USEC_PER_TICK;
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
