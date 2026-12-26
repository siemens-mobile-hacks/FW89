/* SPDX-License-Identifier: MIT */
/*
 * The SCCU's sleep (hal/sccu.h), from doc/hw/clocks.md "SCCU sleep": the set-up of fact 34, the
 * reference measurement of facts 28 and 41, the idle task's mode 3 of fact 29 and the routine of
 * facts 31-33, in the stock's order and with its values.
 */
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sccu.h>
#include <hal/stm.h>

#include "../hal-internal.h"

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

/* Register offsets for the asm below (the bsp's pmb8876_regs.h). */
#define CGU_OSC_OFF        0xA0
#define CGU_CON1_OFF       0xA8
#define CGU_CON2_OFF       0xAC
#define CGU_STAT_OFF       0xB0
#define CGU_SRC_OFF        0xCC
#define SCCU_TDMINI_OFF    0x14
#define SCCU_SLPCTRL_OFF   0x1C
#define SCCU_SCCTRL_OFF    0x2C
#define SCCU_CLKSTA_OFF    0x40
#define SCCU_WAKE_SRC_OFF  0xA0
#define TPU_SRC0_OFF       0xF8
#define EBU_SDRMREF0_OFF   0x40
/* Bases built in the scratch register, so that the block's operands fit the register file. */
#define EBU_BASE_N    0xF0000000
#define TPU_BASE_HI_N 0xF6000000
#define TPU_BASE_LO_N 0x00400000
_Static_assert(EBU_BASE_N == EBU_BASE && (TPU_BASE_HI_N | TPU_BASE_LO_N) == TPU_BASE, "bases");

/* The routine's flag: the EL71's D-cache steps (fact 31). */
#define FLAG_DCACHE 1
/* hal_sccu_sleep_stick() */
#define FLAG_STICK 2
static bool stick;

/* Bits as plain numbers for the asm, checked against the bsp's. */
#define N_SELFREN   0x1000
#define N_SELFRENST 0x800
#define N_SELFREX   0x400
#define N_SELFREXST 0x200
#define N_SLPEN     0x2
#define N_SLPSTP    0x8
#define N_GSMCLK    0x2
#define N_CPUCLK    0x1
#define N_UCSLP     0x1
#define N_UCWUP     0x2
#define N_SRE       0x1000
#define N_SRR       0x2000
#define N_CLRR      0x4000
#define N_PLLUP     0x1
#define N_BYPN      0x100
#define N_LOCK      0x2000
_Static_assert(N_SELFREN == EBU_SDRMREF_SELFREN && N_SELFRENST == EBU_SDRMREF_SELFRENST &&
                       N_SELFREX == EBU_SDRMREF_SELFREX && N_SELFREXST == EBU_SDRMREF_SELFREXST,
        "EBU_SDRMREF");
_Static_assert(N_SLPEN == SCCU_SLPCTRL_SLPEN && N_SLPSTP == SCCU_SLPCTRL_SLPSTP &&
                       N_GSMCLK == SCCU_SCCUCLKSTA_GSMCLK && N_CPUCLK == SCCU_SCCUCLKSTA_CPUCLK &&
                       N_UCSLP == SCCU_SCCTRL_UCSLP && N_UCWUP == SCCU_SCCTRL_UCWUP,
        "SCCU");
_Static_assert(N_SRE == MOD_SRC_SRE && N_SRR == MOD_SRC_SRR && N_CLRR == MOD_SRC_CLRR, "SRC");
_Static_assert(N_PLLUP == CGU_OSC_PLL_POWER_UP && N_BYPN == CGU_OSC_PLL_BYPASS_N &&
                       N_LOCK == CGU_STAT_LOCK,
        "CGU");
#define S_(x) #x
#define S(x)  S_(x)

/* Polls the register at base + off until `done` holds for bit: a second at the slowest clock, against
   7 ms for the oscillator. cnt: a register that is free there. Past it, step 90. */
#define N_POLLS 0x80000
#define WAIT(label, base, off, bit, done, cnt, step)                                               \
	"mov %[" cnt "], #" S(N_POLLS) "\n" label ":\tldr %[t], [%[" base "], #" S(off) "]\n\t"          \
	"tst %[t], #" S(bit) "\n\t" done " " label "5f\n\t"                                             \
	"subs %[" cnt "], %[" cnt "], #1\n\t"                                                          \
	"bne " label "b\n\t"                                                                          \
	"mov %[end], #" S(step) "\n\t"                                                                \
	"b 90f\n" label "5:\t"
#define N_STEP_SDRAM_IN      1
#define N_STEP_GSM_STOP      2
#define N_STEP_CPU_CLOCK     3
#define N_STEP_PLL_LOCK      4
#define N_STEP_GSM_EARLY     5
#define N_STEP_CPU_ABANDONED 6
#define N_STEP_SDRAM_OUT     7
#define N_STEP_GSM_ABANDONED 8
_Static_assert(N_STEP_SDRAM_IN == HAL_SCCU_STEP_SDRAM_IN && N_STEP_GSM_STOP == HAL_SCCU_STEP_GSM_STOP &&
                       N_STEP_CPU_CLOCK == HAL_SCCU_STEP_CPU_CLOCK &&
                       N_STEP_PLL_LOCK == HAL_SCCU_STEP_PLL_LOCK &&
                       N_STEP_GSM_EARLY == HAL_SCCU_STEP_GSM_EARLY &&
                       N_STEP_CPU_ABANDONED == HAL_SCCU_STEP_CPU_ABANDONED &&
                       N_STEP_SDRAM_OUT == HAL_SCCU_STEP_SDRAM_OUT &&
                       N_STEP_GSM_ABANDONED == HAL_SCCU_STEP_GSM_ABANDONED,
        "hal/sccu.h");

/* For step 90: the RTC's mark (hal/rtc.h). */
#define SCU_RTCIF_OFF 0x64
#define RTC_CTRL_OFF  0x10
#define RTC_ALARM_OFF 0x2C
#define N_CLK_SEL     0x10
#define N_MARK_ID     0xFE
#define N_MARK_STEP   17
_Static_assert(SCU_BASE == 0xF4400000 && RTC_BASE == 0xF4700000 && N_CLK_SEL == RTC_CTRL_CLK_SEL &&
                       N_MARK_ID == HAL_RTC_MARK_ID && N_MARK_STEP == HAL_RTC_MARK_STEP_SHIFT,
        "the mark");

#define END_FULL_N      1
#define END_EARLY_N     2
#define END_ABANDONED_N 3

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

void hal_sccu_init(void) {
	/* The SCCU's clock: FPI2 / 2, 13 MHz, which the reference measurement counts (SCU_CLC, the
	   SCCU's CLC; fact 34). */
	SCU_CLC = 2u << MOD_CLC_RMC_SHIFT;
	/* HWACTDI: a sleep starts at SLPEN, not at the TPU's next frame end. */
	SCCU_SLPCTRL = SCCU_SLPCTRL_HWACTDI;
	SCCU_HWWAKEUP = fw89_board()->phone == FW89_PHONE_S75 ? HWWAKEUP_S75 : HWWAKEUP;
	SCCU_SPCR = SCCU_SPCR_DREN;
	SCCU_WAIT = WAIT_STOCK;
	SCCU_SPCR = SCCU_SPCR_DREN | BIT(7);
	SCCU_SPCR = SCCU_SPCR_DREN | BIT(4);
	SCCU_WAKE_SRC = MOD_SRC_SRE;
	SCCU_WAKE_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	if (hal_irq_attach(VIC_SCCU_WAKE_IRQ, wake_irq, NULL) == 0)
		hal_irq_enable(VIC_SCCU_WAKE_IRQ);
	if (hal_irq_attach(VIC_RTC_IRQ, rtc_wake_irq, NULL) == 0) {
		RTC_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
		hal_irq_enable(VIC_RTC_IRQ);
	}
	hal_sccu_lock_watch();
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
	        "tst %[fl], #" S(FLAG_DCACHE) "\n\t"
	        "beq 10f\n"
	        "1:\tmrc p15, 0, APSR_nzcv, c7, c10, 3\n\t"
	        "bne 1b\n\t"
	        "mrc p15, 0, %[t], c1, c0, 0\n\t"
	        "bic %[t], %[t], #4\n\t"
	        "mcr p15, 0, %[t], c1, c0, 0\n"
	        "2:\tmrc p15, 0, APSR_nzcv, c7, c10, 3\n\t"
	        "bne 2b\n"
	        /* (a) the write buffer drained */
	        "10:\tmov %[t], #0\n\t"
	        "mcr p15, 0, %[t], c7, c10, 4\n\t"
	        "nop\n\tnop\n\tnop\n\t"
	        /* (b) SDRAM into self-refresh */
	        "mov %[u], #" S(EBU_BASE_N) "\n\t"
	        "ldr %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SELFREN) "\n\t"
	        "str %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n"
	        WAIT("3", "u", EBU_SDRMREF0_OFF, N_SELFRENST, "bne", "end", N_STEP_SDRAM_IN)
	        "bic %[t], %[t], #" S(N_SELFREN) "\n\t"
	        "str %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n\t"
	        /* (c) CGU_CON1 &= ~0x03700003 */
	        "ldr %[con1], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        "bic %[t], %[con1], #0x03700000\n\t"
	        "bic %[t], %[t], #3\n\t"
	        "str %[t], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        /* (d) CGU_CON2 = (CON2 & ~0x300) | 0x30001377 */
	        "ldr %[con2], [%[cgu], #" S(CGU_CON2_OFF) "]\n\t"
	        "bic %[t], %[con2], #0x300\n\t"
	        "orr %[t], %[t], #0x30000000\n\t"
	        "orr %[t], %[t], #0x1300\n\t"
	        "orr %[t], %[t], #0x77\n\t"
	        "str %[t], [%[cgu], #" S(CGU_CON2_OFF) "]\n\t"
	        /* (e) TDMINI, SLPEN, wait for the GSM clock to stop */
	        "sub %[t], %[n], #1\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_TDMINI_OFF) "]\n\t"
	        "ldr %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SLPEN) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n"
	        WAIT("4", "sccu", SCCU_CLKSTA_OFF, N_GSMCLK, "beq", "u", N_STEP_GSM_STOP)
	        /* (f) fSYS on the oscillator */
	        "ldr %[t], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        "bic %[t], %[t], #0x30000\n\t"
	        "str %[t], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        /* (g) CGU_SRC: SRE cleared, then CLRR */
	        "ldr %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        "bic %[t], %[t], #" S(N_SRE) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_CLRR) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        /* (h) UCSLP; wait for the CPU clock to go, at most 10 000 polls */
	        "ldr %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_UCSLP) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n\t"
	        "mov %[u], #0x2700\n\t"
	        "orr %[u], %[u], #0x10\n"
	        "5:\tldr %[t], [%[sccu], #" S(SCCU_CLKSTA_OFF) "]\n\t"
	        "tst %[t], #" S(N_CPUCLK) "\n\t"
	        "beq 6f\n\t"
	        "subs %[u], %[u], #1\n\t"
	        "bne 5b\n\t"
	        "b 20f\n"
	        /* (i) the PLL and the phase outputs off, bypassed */
	        "6:\tldr %[osc], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        "bic %[t], %[osc], #0x1F00\n\t"
	        "bic %[t], %[t], #0x1F\n\t"
	        "str %[t], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        /* (j) drained, wait for interrupt */
	        "mov %[t], #0\n\t"
	        "mcr p15, 0, %[t], c7, c10, 4\n\t"
	        "mcr p15, 0, %[t], c7, c0, 4\n\t"
	        /* Fact 33: UCWUP, wait for the CPU clock */
	        "ldr %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_UCWUP) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n"
	        WAIT("7", "sccu", SCCU_CLKSTA_OFF, N_CPUCLK, "bne", "u", N_STEP_CPU_CLOCK)
	        "tst %[fl], #" S(FLAG_STICK) "\n\t"
	        "movne %[end], #" S(N_STEP_PLL_LOCK) "\n\t"
	        "bne 90f\n\t"
	        /* the PLL powered, locked, the bypass off, then the saved CGU_OSC */
	        "ldr %[t], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_PLLUP) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_OSC_OFF) "]\n"
	        WAIT("8", "cgu", CGU_STAT_OFF, N_LOCK, "bne", "u", N_STEP_PLL_LOCK)
	        "ldr %[t], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_BYPN) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        "str %[osc], [%[cgu], #" S(CGU_OSC_OFF) "]\n\t"
	        /* CGU_CON1 |= the saved fSYS bits */
	        "and %[u], %[con1], #0x30000\n\t"
	        "ldr %[t], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        "orr %[t], %[t], %[u]\n\t"
	        "str %[t], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        /* the pre-wake-up pending: cleared, wait for the next interrupt (the frame's) */
	        "mov %[end], #" S(END_FULL_N) "\n\t"
	        "ldr %[t], [%[sccu], #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
	        "tst %[t], #" S(N_SRR) "\n\t"
	        "beq 9f\n\t"
	        "orr %[t], %[t], #" S(N_CLRR) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_WAKE_SRC_OFF) "]\n\t"
	        "mov %[t], #0\n\t"
	        "mcr p15, 0, %[t], c7, c10, 4\n\t"
	        "mcr p15, 0, %[t], c7, c0, 4\n"
	        /* no frame interrupt: woken early, SLPSTP and wait for the GSM clock */
	        "9:\tmov %[u], #" S(TPU_BASE_HI_N) "\n\t"
	        "orr %[u], %[u], #" S(TPU_BASE_LO_N) "\n\t"
	        "ldr %[t], [%[u], #" S(TPU_SRC0_OFF) "]\n\t"
	        "tst %[t], #" S(N_SRR) "\n\t"
	        "bne 11f\n\t"
	        "mov %[end], #" S(END_EARLY_N) "\n\t"
	        "ldr %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SLPSTP) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n"
	        WAIT("12", "sccu", SCCU_CLKSTA_OFF, N_GSMCLK, "bne", "u", N_STEP_GSM_EARLY)
	        /* CGU_CON1 and CON2 back */
	        "11:\tstr %[con1], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        "str %[con2], [%[cgu], #" S(CGU_CON2_OFF) "]\n\t"
	        "b 30f\n"
	        /* abandoned: UCWUP, wait for the CPU clock, CON1 and CON2 back */
	        "20:\tmov %[end], #" S(END_ABANDONED_N) "\n\t"
	        "ldr %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_UCWUP) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SCCTRL_OFF) "]\n"
	        WAIT("21", "sccu", SCCU_CLKSTA_OFF, N_CPUCLK, "bne", "u", N_STEP_CPU_ABANDONED)
	        "str %[con1], [%[cgu], #" S(CGU_CON1_OFF) "]\n\t"
	        "str %[con2], [%[cgu], #" S(CGU_CON2_OFF) "]\n"
	        /* SDRAM out of self-refresh */
	        "30:\tmov %[u], #" S(EBU_BASE_N) "\n\t"
	        "ldr %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SELFREX) "\n\t"
	        "str %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n"
	        WAIT("31", "u", EBU_SDRMREF0_OFF, N_SELFREXST, "bne", "osc", N_STEP_SDRAM_OUT)
	        "bic %[t], %[t], #" S(N_SELFREX) "\n\t"
	        "str %[t], [%[u], #" S(EBU_SDRMREF0_OFF) "]\n\t"
	        /* EL71: D-cache invalidated and on (A07FD464) */
	        "tst %[fl], #" S(FLAG_DCACHE) "\n\t"
	        "beq 32f\n\t"
	        "mov %[t], #0\n\t"
	        "mcr p15, 0, %[t], c7, c6, 0\n\t"
	        "mrc p15, 0, %[t], c1, c0, 0\n\t"
	        "orr %[t], %[t], #4\n\t"
	        "mcr p15, 0, %[t], c1, c0, 0\n"
	        /* CGU_SRC: SRE, then CLRR */
	        "32:\tldr %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SRE) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_CLRR) "\n\t"
	        "str %[t], [%[cgu], #" S(CGU_SRC_OFF) "]\n\t"
	        /* abandoned: SLPSTP and wait for the GSM clock */
	        "cmp %[end], #" S(END_ABANDONED_N) "\n\t"
	        "bne 33f\n\t"
	        "ldr %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n\t"
	        "orr %[t], %[t], #" S(N_SLPSTP) "\n\t"
	        "str %[t], [%[sccu], #" S(SCCU_SLPCTRL_OFF) "]\n"
	        WAIT("34", "sccu", SCCU_CLKSTA_OFF, N_GSMCLK, "bne", "u", N_STEP_GSM_ABANDONED)
	        "33:\tb 99f\n"
	        /* a wait that found no end: its step into the RTC's mark, in registers alone, as SDRAM may
	           be asleep; then nothing serves the PMIC any more */
	        "90:\tmov %[t], #0xF4000000\n\t"
	        "orr %[t], %[t], #0x400000\n\t"
	        "mov %[u], #0xAA\n\t"
	        "str %[u], [%[t], #" S(SCU_RTCIF_OFF) "]\n\t"
	        "orr %[t], %[t], #0x300000\n\t"
	        "ldr %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "orr %[u], %[u], #" S(N_CLK_SEL) "\n\t"
	        "str %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "str %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "mov %[u], #0x10000\n"
	        "91:\tsubs %[u], %[u], #1\n\t"
	        "bne 91b\n\t"
	        "ldr %[u], [%[t], #" S(RTC_ALARM_OFF) "]\n\t"
	        "mov %[osc], %[u], lsr #24\n\t"
	        "cmp %[osc], #" S(N_MARK_ID) "\n\t"
	        "orreq %[u], %[u], %[end], lsl #" S(N_MARK_STEP) "\n\t"
	        "streq %[u], [%[t], #" S(RTC_ALARM_OFF) "]\n\t"
	        "ldr %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "bic %[u], %[u], #" S(N_CLK_SEL) "\n\t"
	        "str %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "str %[u], [%[t], #" S(RTC_CTRL_OFF) "]\n\t"
	        "bic %[t], %[t], #0x300000\n\t"
	        "mov %[u], #0\n\t"
	        "str %[u], [%[t], #" S(SCU_RTCIF_OFF) "]\n"
	        "92:\tb 92b\n"
	        "99:"
	        : [t] "=&r"(t), [u] "=&r"(u), [end] "=&r"(end),
	        [con1] "=&r"(con1), [con2] "=&r"(con2), [osc] "=&r"(osc)
	        : [n] "r"(frames), [fl] "r"(flags), [sccu] "r"(SCCU_BASE), [cgu] "r"(CGU_BASE)
	        : "cc", "memory");
	(void)t;
	(void)u;
	return end;
}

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

	bool dcache = fw89_board()->phone == FW89_PHONE_EL71 || fw89_board()->phone == FW89_PHONE_E71;
	uint32_t end = sleep_routine(frames, (dcache ? FLAG_DCACHE : 0) | (stick ? FLAG_STICK : 0));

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
