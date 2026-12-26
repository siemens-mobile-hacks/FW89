/* SPDX-License-Identifier: MIT */
/*
 * System tick and delays (doc/architecture.md section 5, step 6; doc/hw/timers.md).
 *
 * The tick interrupt is GPTU0 timer T2A counting up from a reload value; each overflow reloads it
 * and raises service request 6 (the bsp's unit/gptu sequence). Its rate isn't assumed: at start
 * GPTU0 is measured against STM, the free-running 1 MHz counter hal_boot_early() starts, and
 * NuttX's ticks follow STM, any number per interrupt (timers.md fact 11): on the owner's EL71 the
 * assumed 26 MHz made time run four times fast (fact 9). STM is also the clock source for delays.
 * GPTU0 timer T0 is the watch over that interrupt (flash images): started again by every tick, it
 * overflows WATCH_MS after the last one and raises service request 5, an FIQ, which comes through
 * masked interrupts and serves the PMIC watchdog under the same lease. When the lease runs out
 * there, the thread that masked them has its report (platform_hang_report()).
 * The interrupt serves the PMIC watchdog; with CONFIG_FW89_WATCHDOG only while the watchdog
 * thread's lease runs (platform/watchdog.h), and the boot gets a first lease here.
 */
#include <nuttx/config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/sched.h>
#ifdef CONFIG_SCHED_WORKQUEUE
#include <nuttx/wqueue.h>
#endif

#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <platform/logs.h>
#include <platform/watchdog.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>

#include "arm_internal.h"
#include "chip.h"
#include "tick_math.h"
#include "wdog/wdog.h"
#ifdef CONFIG_SCHED_WORKQUEUE
#include "wqueue/wqueue.h"
#endif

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
static uint32_t tick_irqs, ticks, tick_reload;

#ifndef CONFIG_FW89_RAMBOOT
#define WATCH_SRC 5
#define WATCH_MS  500u
#define T0_RUN \
	(GPTU_T012RUN_T0ARUN | GPTU_T012RUN_T0BRUN | GPTU_T012RUN_T0CRUN | GPTU_T012RUN_T0DRUN)
_Static_assert(PMB887X_WATCH_IRQ == VIC_GPTU0_SRC5_IRQ, "chip.h");

static uint32_t watch_reload;

static void watch_start(uint32_t hz) {
	watch_reload = 0u - hz / 1000u * WATCH_MS;
	/* T0A counts the module clock, B, C and D its carry: 32 bits. D reloads
	 * itself, each other one with the one above it. */
	GPTU_T01IRS(GPTU0) = GPTU_T01IRS_T0AINS_BYPASS | GPTU_T01IRS_T0BINS_CONCAT |
	                     GPTU_T01IRS_T0CINS_CONCAT | GPTU_T01IRS_T0DINS_CONCAT | GPTU_T01IRS_T0AREL |
	                     GPTU_T01IRS_T0BREL | GPTU_T01IRS_T0CREL;
	GPTU_T01OTS(GPTU0) = GPTU_T01OTS_SSR00_D;
	GPTU_T0RDCBA(GPTU0) = watch_reload;
	GPTU_T0DCBA(GPTU0) = watch_reload;
	GPTU_SRSEL(GPTU0) |= GPTU_SRSEL_SSR5_SR00;
	GPTU_SRC(GPTU0, WATCH_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	VIC_CON(PMB887X_WATCH_IRQ) = HAL_IRQ_PRIO_MAX | VIC_CON_FIQ;
	GPTU_T012RUN(GPTU0) = T0_RUN;
	/* The start-up thread's: the others start so (NuttX patch 0037). */
	__asm__ volatile("mrs r3, cpsr\n\tbic r3, r3, #0x40\n\tmsr cpsr_c, r3" : : : "r3", "memory");
}

bool pmb887x_watch_fired(void) {
	GPTU_SRC(GPTU0, WATCH_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	return hal_pmic_wdt_tick();
}

void pmb887x_masked_hang(const uint32_t *regs) {
	platform_hang_report(PLATFORM_HANG_MASKED, "no tick until the watchdog's lease ran out", -1, regs);
	for (;;)
		;
}
#else
#define T0_RUN 0u
static uint32_t watch_reload;

static void watch_start(uint32_t hz) {
	UNUSED(hz);
}

bool pmb887x_watch_fired(void) {
	return false;
}

void pmb887x_masked_hang(const uint32_t *regs) {
	UNUSED(regs);
	for (;;)
		;
}
#endif

static void watch_again(void) {
	if (watch_reload)
		GPTU_T0DCBA(GPTU0) = watch_reload;
}

#define WAKE_OWNERS 48
static struct {
	struct hal_os_wake owner[WAKE_OWNERS];
	uintptr_t key[WAKE_OWNERS];
	size_t n;
	uint32_t instants, other;
	uint64_t since_us;
} g_wake;

static void wake_owner(const struct wdog_s *w, uintptr_t *key, char *name, size_t size) {
	struct tcb_s *t = (struct tcb_s *)(uintptr_t)w->arg;
#ifdef CONFIG_SCHED_WORKQUEUE
	if (w->func == work_timer_expired) {
		struct kwork_wqueue_s *wq = (struct kwork_wqueue_s *)(uintptr_t)w->arg;
		uintptr_t worker = list_is_empty(&wq->pending)
		        ? 0
		        : (uintptr_t)list_first_entry(&wq->pending, struct work_s, node)->worker;
		*key = worker | 1u;
		snprintf(name, size, "w:%08lx", (unsigned long)worker);
		return;
	}
#endif
	if (t && &t->waitdog == w && (t->flags & TCB_FLAG_TTYPE_MASK) == TCB_FLAG_TTYPE_PTHREAD) {
		*key = (uintptr_t)t | 2u;
		snprintf(name, size, "%.10s:p:%08lx", get_task_name(t),
		        (unsigned long)(uintptr_t)t->entry.pthread);
	} else if (t && &t->waitdog == w) {
		*key = (uintptr_t)t | 2u;
		snprintf(name, size, "%s", get_task_name(t));
	} else {
		*key = (uintptr_t)w->func;
		snprintf(name, size, "f:%08lx", (unsigned long)(uintptr_t)w->func);
	}
}

/* Before the tick at `now` runs the timers: count those it will expire. */
static void wake_count(clock_t now) {
	bool any = false;
	struct wdog_s *w;
	list_for_every_entry(&g_wdactivelist, w, struct wdog_s, node) {
		if (!clock_compare(w->expired, now))
			break;
		any = true;
		uintptr_t key;
		char name[sizeof(g_wake.owner[0].owner)];
		wake_owner(w, &key, name, sizeof(name));
		size_t i = 0;
		while (i < g_wake.n && g_wake.key[i] != key)
			i++;
		if (i == g_wake.n) {
			if (i == WAKE_OWNERS) {
				g_wake.other++;
				continue;
			}
			g_wake.key[i] = key;
			memcpy(g_wake.owner[i].owner, name, sizeof(name));
			g_wake.owner[i].count = 0;
			g_wake.n++;
		}
		g_wake.owner[i].count++;
	}
	if (any)
		g_wake.instants++;
}

size_t hal_os_wakeups(struct hal_os_wake *out, size_t max, uint32_t *instants, uint64_t *since_us) {
	irqstate_t flags = up_irq_save();
	size_t n = g_wake.n < max ? g_wake.n : max;
	memcpy(out, g_wake.owner, n * sizeof(*out));
	if (n < max && g_wake.other) {
		snprintf(out[n].owner, sizeof(out[n].owner), "other");
		out[n++].count = g_wake.other;
	}
	*instants = g_wake.instants;
	*since_us = g_wake.since_us;
	up_irq_restore(flags);
	return n;
}

void hal_os_wakeups_reset(void) {
	irqstate_t flags = up_irq_save();
	g_wake.n = 0;
	g_wake.instants = g_wake.other = 0;
	g_wake.since_us = hal_time_us();
	pmb887x_irq_counts_reset();
	up_irq_restore(flags);
}

static int tick_isr(int irq, void *context, void *arg) {
	UNUSED(irq);
	UNUSED(arg);

	GPTU_SRC(GPTU0, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	watch_again();
	if (hal_pmic_wdt_tick())
		platform_hang_report(PLATFORM_HANG_STARVED, "the watchdog's lease ran out", -1, context);
	pmb887x_fiq_report();
	tick_irqs++;
	uint32_t due = tick_due(hal_stm_us64(), &next_tick_us, CONFIG_USEC_PER_TICK);
#ifdef CONFIG_SCHED_CPULOAD_EXTCLK
	/* The debug image's CPU load (/proc/cpuload) samples at the tick, as SYSCLK did, without a
	   timer of its own that would end every SCCU sleep at the next tick (D86). The ticks a sleep
	   took go to the task the sleep returned to: the idle task. */
	if (due)
		nxsched_process_cpuload_ticks(due);
#endif
	for (; due > 0; due--) {
		wake_count(clock_systime_ticks() + 1);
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
	tick_reload = reload;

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
	watch_start(hz);
#endif
}

/* The NuttX timers are wdogs, ordered by the tick they expire at; the tick that runs them is due
   at next_tick_us, the ones after it a tick period apart. */
#define OS_SLEEP_MARGIN_US (2u * 4615u)

uint32_t hal_os_sleep_budget_us(void) {
	if (list_is_empty(&g_wdactivelist))
		return UINT32_MAX;
	int64_t ahead = (int64_t)(wd_next_expire() - clock_systime_ticks());
	if (ahead <= 0)
		return 0;
	uint64_t due = next_tick_us + (uint64_t)(ahead - 1) * CONFIG_USEC_PER_TICK;
	uint64_t now = hal_stm_us64();
	/* The stock's "NUS-Tick" client ends a sleep two of its ticks, TDMA frames, before the first
	   OS timer (doc/hw/clocks.md fact 30). */
	if (due <= now + OS_SLEEP_MARGIN_US)
		return 0;
	due -= OS_SLEEP_MARGIN_US;
	return due - now > UINT32_MAX ? UINT32_MAX : (uint32_t)(due - now);
}

/* A task's own timeout (a sleep, a timed wait) is the wdog in its TCB, with the TCB as the
   argument: the task's name, a pthread's (which carry their task's) with its start routine. */
void hal_os_sleep_limit(char *out, size_t size) {
	if (list_is_empty(&g_wdactivelist)) {
		snprintf(out, size, "-");
		return;
	}
	struct wdog_s *w = list_first_entry(&g_wdactivelist, struct wdog_s, node);
	struct tcb_s *t = (struct tcb_s *)(uintptr_t)w->arg;
	if (t && &t->waitdog == w && (t->flags & TCB_FLAG_TTYPE_MASK) == TCB_FLAG_TTYPE_PTHREAD)
		snprintf(out, size, "%.6s:%lx", get_task_name(t), (unsigned long)(uintptr_t)t->entry.pthread);
	else if (t && &t->waitdog == w)
		snprintf(out, size, "%s", get_task_name(t));
	else
		snprintf(out, size, "%lx", (unsigned long)(uintptr_t)w->func);
}

/* The tick paused across the sleep (D86, the owner's choice of 2026-12-12): its interrupt would
   end the sleep early. */
void hal_os_sleep_enter(void) {
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR; /* and the watch's run bits 0 */
}

/* Started again with a whole period, and its interrupt raised now: the time jumped by the sleep
   (hal/stm.h), so tick_isr() runs every tick that came due. */
void hal_os_sleep_exit(void) {
	GPTU_T2(GPTU0) = tick_reload;
	watch_again();
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR | (watch_reload ? T0_RUN : 0u);
	GPTU_SRC(GPTU0, TICK_SRC) = MOD_SRC_SETR | MOD_SRC_SRE;
}

void up_udelay(useconds_t microseconds) {
	uint32_t start = hal_stm_us();

	while (hal_stm_us() - start <= microseconds)
		;
}
