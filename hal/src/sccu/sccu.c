/* SPDX-License-Identifier: MIT */
/*
 * The SCCU's sleep (hal/sccu.h), from doc/hw/clocks.md "SCCU sleep": the set-up of fact 34, the
 * reference measurement of facts 28 and 41, the idle task's mode 3 of fact 29 and the routine of
 * facts 31-33, in the stock's order and with its values. The SGOLD's routine is in sccu_sgold.c, its
 * set-up and its idle task differ as doc/hw/sgold-sleep.md says ("sleep fact N" here).
 */
#include <stdint.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>
#include <hal/board.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sccu.h>
#include <hal/stm.h>

#include "../hal-internal.h"

/* An operand of the asm below. */
#define R(name) "%[" #name "]"
#include "sccu_steps.h"
#ifdef FW89_BOARD_CPU_PMB8875
#include <hal/sgold.h>

#include "sccu_sgold.h"
#endif

#define PSR_IF (BIT(7) | BIT(6))

/* Fact 34: HWWAKEUP RTC_EN | KPD_EN | SIM_EN | ICU_EN, the S75's also EXT_EN; SPCR's three
   writes; WAIT 0x3F with PREWUP 1 (the pre-wake-up two frames before the end). */
#define HWWAKEUP     (SCCU_HWWAKEUP_RTC_EN | SCCU_HWWAKEUP_KPD_EN | SCCU_HWWAKEUP_SIM_EN | SCCU_HWWAKEUP_ICU_EN)
#define HWWAKEUP_S75 (HWWAKEUP | SCCU_HWWAKEUP_EXT_EN)
_Static_assert(HWWAKEUP == 0x00010700 && HWWAKEUP_S75 == 0x00011700, "fact 34's values");
#define WAIT_STOCK ((1u << SCCU_WAIT_PREWUP_SHIFT) | (0x3Fu << SCCU_WAIT_WAIT_SHIFT))

/* Fact 41: a valid measurement has REFPOS 0x80 (bit 23) and REFOUT above 0x10. */
#define REF_POS_VALID BIT(23)
#define REF_OUT_MIN   0x10u

static bool stick;

#ifdef FW89_BOARD_CPU_PMB8875
/* The ITCM, where hal/src/boot/head.S put it; nothing else uses it. */
#define ITCM      ((volatile uint32_t *)0x01000000)
#define ITCM_SIZE 0x2000u
/* The type of the RF part among the straps (sgold-hwid.md fact 4). */
#define STRAP_RF BIT(5)

/* Sleep fact 6: order A has no second variant. */
static uint32_t routine_flags(void) {
	uint32_t second = hal_board_facts()->straps & STRAP_RF ? SGOLD_SLEEP_SECOND : 0;

	switch (fw89_board()->sleep_order) {
		case FW89_SLEEP_ORDER_B:
			return SGOLD_SLEEP_ORDER_B | second;
		case FW89_SLEEP_ORDER_C:
			return SGOLD_SLEEP_ORDER_C | second;
		default:
			return 0;
	}
}

static bool routine_load(void) {
	const size_t words = (size_t)(sgold_sleep_routine_end - sgold_sleep_routine);

	if (words * sizeof(uint32_t) > ITCM_SIZE)
		return false;
	for (size_t i = 0; i < words; i++)
		ITCM[i] = sgold_sleep_routine[i];
	for (size_t i = 0; i < words; i++)
		if (ITCM[i] != sgold_sleep_routine[i])
			return false;
	return true;
}

const char *hal_sccu_routine(void) {
	const uint32_t f = routine_flags();
	const bool second = f & SGOLD_SLEEP_SECOND;

	return f & SGOLD_SLEEP_ORDER_B ? (second ? "B2" : "B") : f & SGOLD_SLEEP_ORDER_C ? (second ? "C2" : "C") : "A";
}

uint32_t hal_sccu_busy(void) {
	uint32_t busy = 0;

	if ((CGU_CON2 & CGU_CON2_DSP_CLKSEL) != CGU_CON2_DSP_CLKSEL_DISABLE)
		busy |= HAL_SCCU_BUSY_DSP;
	if (!(GPTU_CLC(GPTU1) & MOD_CLC_DISS) && (GPTU_T012RUN(GPTU1) & GPTU_T012RUN_T2ARUN))
		busy |= HAL_SCCU_BUSY_CHARGE;
	if ((CGU_CON1 & CGU_CON1_AHB_CLKSEL) != CGU_CON1_AHB_CLKSEL_PLL)
		busy |= HAL_SCCU_BUSY_FAST;
	return busy;
}
#else
const char *hal_sccu_routine(void) {
	return "-";
}
#endif

static void wake_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	SCCU_WAKE_SRC |= MOD_SRC_CLRR;
}

/* RTC_EN restarts the oscillator. The CPU also needs an interrupt to leave WFI.
   Leave the alarm status and the retained time-set marker to the RTC owner. */
static void rtc_wake_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	RTC_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
}

/* The CGU's interrupt: the PLL lost its lock (clocks.md fact 51). Off with the PLL (hal_sccu_sleep). */
static volatile uint32_t lock_lost;

#define LOCK_LOGS  4u
#define LOCK_LIMIT 100u

static void cgu_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	uint32_t stat = CGU_STAT, n = ++lock_lost;

	CGU_SRC |= MOD_SRC_CLRR;
	if (n <= LOCK_LOGS)
		hal_log(HAL_LOG_ERR, "clock: PLL lock lost, count=%lu CGU_STAT=%08lx OSC=%08lx", (unsigned long)n,
		        (unsigned long)stat, (unsigned long)CGU_OSC);
	if (n >= LOCK_LIMIT)
		hal_irq_disable(VIC_CGU_IRQ);
}

void hal_sccu_lock_watch(void) {
	if (hal_irq_attach(VIC_CGU_IRQ, cgu_irq, NULL) < 0)
		return;
	CGU_SRC &= ~MOD_SRC_SRE;
	CGU_SRC |= MOD_SRC_CLRR;
	CGU_SRC |= MOD_SRC_SRE;
	hal_irq_enable(VIC_CGU_IRQ);
}

uint32_t hal_sccu_lock_lost(void) {
	return lock_lost;
}

bool hal_sccu_init(void) {
#ifdef FW89_BOARD_CPU_PMB8875
	/* Sleep fact 1. */
	const uint32_t wakeup = HWWAKEUP_S75;
	const uint32_t spcr = fw89_board()->sleep_order == FW89_SLEEP_ORDER_C ? SCCU_SPCR_DREN : 0;

	if (!routine_load())
		return false;
#else
	const uint32_t wakeup = fw89_board()->phone == FW89_PHONE_S75 ? HWWAKEUP_S75 : HWWAKEUP;
	const uint32_t spcr = SCCU_SPCR_DREN;
#endif
	/* The SCCU's clock: FPI2 / 2, 13 MHz, which the reference measurement counts (SCU_CLC, the
	   SCCU's CLC; fact 34). */
	SCU_CLC = 2u << MOD_CLC_RMC_SHIFT;
	/* HWACTDI: a sleep starts at SLPEN, not at the TPU's next frame end. */
	SCCU_SLPCTRL = SCCU_SLPCTRL_HWACTDI;
	SCCU_HWWAKEUP = wakeup;
	SCCU_SPCR = spcr;
	SCCU_WAIT = WAIT_STOCK;
#ifndef FW89_BOARD_CPU_PMB8875
	SCCU_SPCR = SCCU_SPCR_DREN | BIT(7);
	SCCU_SPCR = SCCU_SPCR_DREN | BIT(4);
#endif
	SCCU_WAKE_SRC = MOD_SRC_SRE;
	SCCU_WAKE_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	if (hal_irq_attach(VIC_SCCU_WAKE_IRQ, wake_irq, NULL) == 0)
		hal_irq_enable(VIC_SCCU_WAKE_IRQ);
	if (hal_irq_attach(VIC_RTC_IRQ, rtc_wake_irq, NULL) == 0) {
		RTC_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
		hal_irq_enable(VIC_RTC_IRQ);
	}
	return true;
}

/* Fact 28's restart (the stock's A054ED34): SLPRST, SLPSTP and REFEN cleared, then REFEN. */
void hal_sccu_ref_start(void) {
	SCCU_SLPCTRL &= ~SCCU_SLPCTRL_SLPRST;
	SCCU_SLPCTRL &= ~SCCU_SLPCTRL_SLPSTP;
	SCCU_SLPCTRL &= ~SCCU_SLPCTRL_REFEN;
	SCCU_SLPCTRL |= SCCU_SLPCTRL_REFEN;
}

uint32_t hal_sccu_ref_out(void) {
	return SCCU_REF & SCCU_REF_REFOUT;
}

enum hal_sccu_ref hal_sccu_ref_state(void) {
	uint32_t ctrl = SCCU_SLPCTRL;

	if (ctrl & SCCU_SLPCTRL_REFERR)
		return HAL_SCCU_REF_FAILED;
	if (ctrl & SCCU_SLPCTRL_REFEN)
		return HAL_SCCU_REF_RUNNING;
	uint32_t ref = SCCU_REF;
	if ((ref & REF_POS_VALID) && (ref & SCCU_REF_REFOUT) > REF_OUT_MIN)
		return HAL_SCCU_REF_VALID;
	return HAL_SCCU_REF_FAILED;
}

#ifdef FW89_BOARD_CPU_PMB8875
static uint32_t run_routine(uint32_t frames) {
	sgold_sleep_fn asleep = (sgold_sleep_fn)(uintptr_t)ITCM;

	return asleep(frames, routine_flags() | (stick ? SGOLD_SLEEP_STICK : 0));
}
#else
/*
 * Facts 31-33 in one asm block, from SRAM: between the self-refresh entry and exit nothing reads or
 * writes SDRAM or the flash. CGU_CON1, CGU_CON2 and CGU_OSC as found stay in registers, as in the
 * stock's routine: no data memory at all is used while the clocks are down. Returns the end (END_*)
 * and leaves TDMOUT for the caller.
 */
HAL_RAMFUNC static uint32_t sleep_routine(uint32_t frames, uint32_t flags) {
	uint32_t t, u, end, con1, con2, osc;

	__asm__ volatile(
	        /* EL71: D-cache cleaned, off, cleaned again (A07FD48C, A07FD524). */
	        "tst " R(fl) ", #" S(FLAG_DCACHE) "\n\t"
	        "beq 10f\n"
	        DCACHE_OFF("c10")
	        /* (a) the write buffer drained */
	        "10:\t" DRAIN
	        "nop\n\tnop\n\tnop\n\t"
	        /* (b) SDRAM into self-refresh */
	        SDRAM_IN(end)
	        /* (c) */
	        CON1_LOW
	        /* (d) CGU_CON2 = (CON2 & ~0x300) | 0x30001377 */
	        "ldr " R(con2) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"
	        "bic " R(t) ", " R(con2) ", #0x300\n\t"
	        "orr " R(t) ", " R(t) ", #0x30000000\n\t"
	        "orr " R(t) ", " R(t) ", #0x1300\n\t"
	        "orr " R(t) ", " R(t) ", #0x77\n\t"
	        "str " R(t) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"
	        /* (e), (f) */
	        SLEEP_FRAMES
	        /* (g) */
	        LOCK_WATCH_OFF
	        /* (h) */
	        CPU_STOP
	        /* (i) */
	        PLL_OFF
	        /* (j) drained, wait for interrupt */
	        DRAIN
	        "mcr p15, 0, " R(t) ", c7, c0, 4\n\t"
	        /* Fact 33 */
	        CPU_START("7", N_STEP_CPU_CLOCK)
	        PLL_ON
	        /* CGU_CON1 |= the saved fSYS bits */
	        "and " R(u) ", " R(con1) ", #0x30000\n\t"
	        "ldr " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"
	        "orr " R(t) ", " R(t) ", " R(u) "\n\t"
	        "str " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"
	        /* the pre-wake-up pending: cleared, wait for the next interrupt (the frame's) */
	        "mov " R(end) ", #" S(END_FULL_N) "\n\t"
	        "ldr " R(t) ", [" R(sccu) ", #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
	        "tst " R(t) ", #" S(N_SRR) "\n\t"
	        "beq 9f\n\t"
	        "orr " R(t) ", " R(t) ", #" S(N_CLRR) "\n\t"
	        "str " R(t) ", [" R(sccu) ", #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
	        DRAIN
	        "mcr p15, 0, " R(t) ", c7, c0, 4\n"
	        "9:\t" FRAME_OR_EARLY
	        /* CGU_CON1 and CON2 back */
	        "11:\tstr " R(con1) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"
	        "str " R(con2) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n\t"
	        "b 30f\n"
	        /* abandoned: CON1 and CON2 back */
	        "20:\tmov " R(end) ", #" S(END_ABANDONED_N) "\n\t"
	        CPU_START("21", N_STEP_CPU_ABANDONED)
	        "str " R(con1) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"
	        "str " R(con2) ", [" R(cgu) ", #" S(CGU_CON2_OFF) "]\n"
	        "30:\t" SDRAM_OUT(osc)
	        /* EL71: D-cache invalidated and on (A07FD464) */
	        "tst " R(fl) ", #" S(FLAG_DCACHE) "\n\t"
	        "beq 32f\n\t"
	        DCACHE_ON
	        "32:\t" LOCK_WATCH_ON
	        /* abandoned: the GSM clock on */
	        "cmp " R(end) ", #" S(END_ABANDONED_N) "\n\t"
	        "bne 33f\n\t"
	        GSM_START("34", N_STEP_GSM_ABANDONED)
	        "33:\tb 99f\n"
	        STUCK
	        "99:"
	        : [t] "=&r"(t), [u] "=&r"(u), [end] "=&r"(end),
	        [con1] "=&r"(con1), [con2] "=&r"(con2), [osc] "=&r"(osc)
	        : [n] "r"(frames), [fl] "r"(flags), [sccu] "r"(SCCU_BASE), [cgu] "r"(CGU_BASE)
	        : "cc", "memory");
	(void)t;
	(void)u;
	return end;
}

static uint32_t run_routine(uint32_t frames) {
	bool dcache = fw89_board()->phone == FW89_PHONE_EL71 || fw89_board()->phone == FW89_PHONE_E71;

	return sleep_routine(frames, (dcache ? FLAG_DCACHE : 0) | (stick ? FLAG_STICK : 0));
}
#endif

/* Fact 29 step 3 (A054ED14): TPU INT1 off, its request cleared. */
static void mid_irq_off(void) {
	uint32_t v = TPU_SRC(1) & ~MOD_SRC_SRE;

	TPU_SRC(1) = v;
	TPU_SRC(1) = v | MOD_SRC_CLRR;
}

/* Fact 29 step 8 (A054ECF4): on again, a request from the frozen frame's second half cleared. */
static void mid_irq_on(void) {
	TPU_SRC(1) |= MOD_SRC_SRE;
	TPU_SRC(1) |= MOD_SRC_CLRR;
}

static bool frame_pending(void) {
	return (TPU_SRC(0) & MOD_SRC_SRR) != 0;
}

/* The TPU's counter, and whether a frame interrupt came, as one consistent reading. */
static uint32_t tpu_now(bool *wrapped) {
	uint32_t c;
	bool w;

	do {
		w = frame_pending();
		c = TPU_COUNTER & TPU_COUNTER_VALUE;
	} while (w != frame_pending());
	*wrapped = w;
	return c;
}

void hal_sccu_sleep_stick(void) {
	stick = true;
}

void hal_sccu_sleep(uint32_t frames, struct hal_sccu_sleep *out) {
	uint32_t psr;
	struct hal_clock_wait w;

	*out = (struct hal_sccu_sleep){.end = HAL_SCCU_NOT_ALIGNED};
	if (frames < HAL_SCCU_MIN_FRAMES || frames > HAL_SCCU_MAX_FRAMES)
		return;
	__asm__ volatile("mrs %0, cpsr" : "=r"(psr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr | PSR_IF) : "memory");

#ifdef FW89_BOARD_CPU_PMB8875
	hal_sgold_ebu_follow_ahb();
#endif
	bool mid = (TPU_SRC(1) & MOD_SRC_SRE) != 0;
	if (mid)
		mid_irq_off();
	hal_clock_wait(HAL_CLOCK_6M5, &w);
	if (w.level != HAL_CLOCK_6M5 || !frame_pending()) {
		if (w.level != HAL_CLOCK_6M5)
			out->end = HAL_SCCU_DMA;
		if (mid)
			mid_irq_on();
		__asm__ volatile("msr cpsr_c, %0" : : "r"(psr) : "memory");
		return;
	}
	uint32_t ticks = (TPU_OVERFLOW & TPU_OVERFLOW_VALUE) + 1;
	uint32_t s0 = STM_TIM0;
	uint32_t c0 = TPU_COUNTER & TPU_COUNTER_VALUE;
	TPU_SRC(0) |= MOD_SRC_CLRR;

	uint32_t end = run_routine(frames);

	bool wrapped;
	uint32_t s1 = STM_TIM0;
	uint32_t c1 = tpu_now(&wrapped);
	uint32_t slept = (SCCU_TDMOUT & SCCU_TDMOUT_TDMAOUT) + 1;
	if (mid)
		mid_irq_on();
	__asm__ volatile("msr cpsr_c, %0" : : "r"(psr) : "memory");

	/* Facts 43-44: the GSM timer stood still for the frames slept, so from the consumed frame
	   interrupt to now the air moved on by those frames, plus a frame if the timer has passed its
	   end since, plus the counter's own difference. */
	int64_t real_ticks = (int64_t)(slept + (wrapped ? 1 : 0)) * ticks + (int64_t)c1 - (int64_t)c0;
	out->end = end == END_FULL_N ? HAL_SCCU_FULL : end == END_EARLY_N ? HAL_SCCU_EARLY : HAL_SCCU_ABANDONED;
	out->frames = slept + 1;
	out->real_us = real_ticks > 0 ? (uint32_t)((uint64_t)real_ticks * HAL_SCCU_FRAME_NS / ticks / 1000u) : 0;
	out->stm_us = s1 - s0;
}
