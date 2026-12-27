/* SPDX-License-Identifier: MIT */
/*
 * The steps that the SCCU's sleep routines share, as assembler text: sleep_routine() of sccu.c
 * (SGOLD2) and sgold_sleep_routine() of sccu_sgold.c. The file that includes this defines R(name), a
 * register's text for t, u, end, con1, con2, osc, n, fl, sccu and cgu. t and u are free between steps.
 */
#pragma once

#include <hal/rtc.h>
#include <hal/sccu.h>
#include <pmb887x.h>

/* Register offsets (the same in the bsp's pmb8875_regs.h and pmb8876_regs.h). */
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

/* Flags in R(fl). */
#define FLAG_DCACHE 1 /* SGOLD2: the EL71's D-cache steps (clocks.md fact 31) */
#define FLAG_STICK  2 /* hal_sccu_sleep_stick() */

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
   7 ms for the oscillator. cnt: a register that is free there. Past it, STUCK. */
#define N_POLLS 0x80000
#define WAIT(label, base, off, bit, done, cnt, step)                                               \
	"mov " R(cnt) ", #" S(N_POLLS) "\n" label ":\tldr " R(t) ", [" R(base) ", #" S(off) "]\n\t"       \
	"tst " R(t) ", #" S(bit) "\n\t" done " " label "5f\n\t"                                         \
	"subs " R(cnt) ", " R(cnt) ", #1\n\t"                                                          \
	"bne " label "b\n\t"                                                                          \
	"mov " R(end) ", #" S(step) "\n\t"                                                             \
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

/* For STUCK: the RTC's mark (hal/rtc.h). */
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

/* base's register at off |= bits. */
#define SET(base, off, bits)                                                                       \
	"ldr " R(t) ", [" R(base) ", #" S(off) "]\n\t"                                                   \
	"orr " R(t) ", " R(t) ", #" S(bits) "\n\t"                                                      \
	"str " R(t) ", [" R(base) ", #" S(off) "]\n\t"

/* D-cache cleaned, off, cleaned again. how: c10 test and clean, c14 also invalidate. */
#define DCACHE_OFF(how)                                                                            \
	"1:\tmrc p15, 0, APSR_nzcv, c7, " how ", 3\n\t"                                                 \
	"bne 1b\n\t"                                                                                   \
	"mrc p15, 0, " R(t) ", c1, c0, 0\n\t"                                                           \
	"bic " R(t) ", " R(t) ", #4\n\t"                                                                \
	"mcr p15, 0, " R(t) ", c1, c0, 0\n"                                                             \
	"2:\tmrc p15, 0, APSR_nzcv, c7, " how ", 3\n\t"                                                 \
	"bne 2b\n"

#define DCACHE_ON                                                                                  \
	"mov " R(t) ", #0\n\t"                                                                          \
	"mcr p15, 0, " R(t) ", c7, c6, 0\n\t"                                                           \
	"mrc p15, 0, " R(t) ", c1, c0, 0\n\t"                                                           \
	"orr " R(t) ", " R(t) ", #4\n\t"                                                                \
	"mcr p15, 0, " R(t) ", c1, c0, 0\n"

/* The write buffer drained. */
#define DRAIN                                                                                      \
	"mov " R(t) ", #0\n\t"                                                                          \
	"mcr p15, 0, " R(t) ", c7, c10, 4\n\t"

/* SDRAM into self-refresh, and out of it. */
#define SDRAM_IN(cnt)                                                                              \
	"mov " R(u) ", #" S(EBU_BASE_N) "\n\t"                                                          \
	SET(u, EBU_SDRMREF0_OFF, N_SELFREN)                                                            \
	WAIT("3", u, EBU_SDRMREF0_OFF, N_SELFRENST, "bne", cnt, N_STEP_SDRAM_IN)                       \
	"bic " R(t) ", " R(t) ", #" S(N_SELFREN) "\n\t"                                                 \
	"str " R(t) ", [" R(u) ", #" S(EBU_SDRMREF0_OFF) "]\n\t"

#define SDRAM_OUT(cnt)                                                                             \
	"mov " R(u) ", #" S(EBU_BASE_N) "\n\t"                                                          \
	SET(u, EBU_SDRMREF0_OFF, N_SELFREX)                                                            \
	WAIT("31", u, EBU_SDRMREF0_OFF, N_SELFREXST, "bne", cnt, N_STEP_SDRAM_OUT)                     \
	"bic " R(t) ", " R(t) ", #" S(N_SELFREX) "\n\t"                                                 \
	"str " R(t) ", [" R(u) ", #" S(EBU_SDRMREF0_OFF) "]\n\t"

/* CGU_CON1 &= ~0x03700003, the value found in con1. */
#define CON1_LOW                                                                                   \
	"ldr " R(con1) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"                                        \
	"bic " R(t) ", " R(con1) ", #0x03700000\n\t"                                                    \
	"bic " R(t) ", " R(t) ", #3\n\t"                                                                \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"

/* TDMINI, SLPEN, wait for the GSM clock to stop, fSYS on the oscillator. */
#define SLEEP_FRAMES                                                                               \
	"sub " R(t) ", " R(n) ", #1\n\t"                                                                \
	"str " R(t) ", [" R(sccu) ", #" S(SCCU_TDMINI_OFF) "]\n\t"                                       \
	SET(sccu, SCCU_SLPCTRL_OFF, N_SLPEN)                                                           \
	WAIT("4", sccu, SCCU_CLKSTA_OFF, N_GSMCLK, "beq", u, N_STEP_GSM_STOP)                          \
	"ldr " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"                                           \
	"bic " R(t) ", " R(t) ", #0x30000\n\t"                                                          \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_CON1_OFF) "]\n\t"

/* CGU_SRC: SRE cleared, then CLRR; and SRE again. */
#define LOCK_WATCH_OFF                                                                             \
	"ldr " R(t) ", [" R(cgu) ", #" S(CGU_SRC_OFF) "]\n\t"                                            \
	"bic " R(t) ", " R(t) ", #" S(N_SRE) "\n\t"                                                     \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_SRC_OFF) "]\n\t"                                            \
	"orr " R(t) ", " R(t) ", #" S(N_CLRR) "\n\t"                                                    \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_SRC_OFF) "]\n\t"

#define LOCK_WATCH_ON                                                                              \
	SET(cgu, CGU_SRC_OFF, N_SRE)                                                                   \
	"orr " R(t) ", " R(t) ", #" S(N_CLRR) "\n\t"                                                    \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_SRC_OFF) "]\n\t"

/* UCSLP; wait for the CPU clock to go, at most 10 000 polls: on to label 6, or 20. */
#define CPU_STOP                                                                                   \
	SET(sccu, SCCU_SCCTRL_OFF, N_UCSLP)                                                            \
	"mov " R(u) ", #0x2700\n\t"                                                                     \
	"orr " R(u) ", " R(u) ", #0x10\n"                                                               \
	"5:\tldr " R(t) ", [" R(sccu) ", #" S(SCCU_CLKSTA_OFF) "]\n\t"                                   \
	"tst " R(t) ", #" S(N_CPUCLK) "\n\t"                                                            \
	"beq 6f\n\t"                                                                                   \
	"subs " R(u) ", " R(u) ", #1\n\t"                                                               \
	"bne 5b\n\t"                                                                                   \
	"b 20f\n"

/* The PLL and the phase outputs off, bypassed; the value found in osc. */
#define PLL_OFF                                                                                    \
	"6:\tldr " R(osc) ", [" R(cgu) ", #" S(CGU_OSC_OFF) "]\n\t"                                      \
	"bic " R(t) ", " R(osc) ", #0x1F00\n\t"                                                         \
	"bic " R(t) ", " R(t) ", #0x1F\n\t"                                                             \
	"str " R(t) ", [" R(cgu) ", #" S(CGU_OSC_OFF) "]\n\t"

/* UCWUP, wait for the CPU clock. */
#define CPU_START(label, step)                                                                     \
	SET(sccu, SCCU_SCCTRL_OFF, N_UCWUP)                                                            \
	WAIT(label, sccu, SCCU_CLKSTA_OFF, N_CPUCLK, "bne", u, step)

/* The PLL powered, locked, the bypass off, then the saved CGU_OSC. */
#define PLL_ON                                                                                     \
	"tst " R(fl) ", #" S(FLAG_STICK) "\n\t"                                                         \
	"movne " R(end) ", #" S(N_STEP_PLL_LOCK) "\n\t"                                                 \
	"bne 90f\n\t"                                                                                  \
	SET(cgu, CGU_OSC_OFF, N_PLLUP)                                                                 \
	WAIT("8", cgu, CGU_STAT_OFF, N_LOCK, "bne", u, N_STEP_PLL_LOCK)                                \
	SET(cgu, CGU_OSC_OFF, N_BYPN)                                                                  \
	"str " R(osc) ", [" R(cgu) ", #" S(CGU_OSC_OFF) "]\n\t"

/* No frame interrupt: woken early, SLPSTP and wait for the GSM clock. On to label 11. */
#define FRAME_OR_EARLY                                                                             \
	"mov " R(u) ", #" S(TPU_BASE_HI_N) "\n\t"                                                       \
	"orr " R(u) ", " R(u) ", #" S(TPU_BASE_LO_N) "\n\t"                                             \
	"ldr " R(t) ", [" R(u) ", #" S(TPU_SRC0_OFF) "]\n\t"                                             \
	"tst " R(t) ", #" S(N_SRR) "\n\t"                                                               \
	"bne 11f\n\t"                                                                                  \
	"mov " R(end) ", #" S(END_EARLY_N) "\n\t"                                                       \
	GSM_START("12", N_STEP_GSM_EARLY)

/* SLPSTP and wait for the GSM clock. */
#define GSM_START(label, step)                                                                     \
	SET(sccu, SCCU_SLPCTRL_OFF, N_SLPSTP)                                                          \
	WAIT(label, sccu, SCCU_CLKSTA_OFF, N_GSMCLK, "bne", u, step)

/* Label 90, a wait that found no end: its step into the RTC's mark, in registers alone, as SDRAM may
   be asleep; then nothing serves the PMIC any more. */
#define STUCK                                                                                      \
	"90:\tmov " R(t) ", #0xF4000000\n\t"                                                            \
	"orr " R(t) ", " R(t) ", #0x400000\n\t"                                                         \
	"mov " R(u) ", #0xAA\n\t"                                                                       \
	"str " R(u) ", [" R(t) ", #" S(SCU_RTCIF_OFF) "]\n\t"                                            \
	"orr " R(t) ", " R(t) ", #0x300000\n\t"                                                         \
	"ldr " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"orr " R(u) ", " R(u) ", #" S(N_CLK_SEL) "\n\t"                                                 \
	"str " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"str " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"mov " R(u) ", #0x10000\n"                                                                      \
	"91:\tsubs " R(u) ", " R(u) ", #1\n\t"                                                          \
	"bne 91b\n\t"                                                                                  \
	"ldr " R(u) ", [" R(t) ", #" S(RTC_ALARM_OFF) "]\n\t"                                            \
	"mov " R(osc) ", " R(u) ", lsr #24\n\t"                                                         \
	"cmp " R(osc) ", #" S(N_MARK_ID) "\n\t"                                                         \
	"orreq " R(u) ", " R(u) ", " R(end) ", lsl #" S(N_MARK_STEP) "\n\t"                             \
	"streq " R(u) ", [" R(t) ", #" S(RTC_ALARM_OFF) "]\n\t"                                          \
	"ldr " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"bic " R(u) ", " R(u) ", #" S(N_CLK_SEL) "\n\t"                                                 \
	"str " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"str " R(u) ", [" R(t) ", #" S(RTC_CTRL_OFF) "]\n\t"                                             \
	"bic " R(t) ", " R(t) ", #0x300000\n\t"                                                         \
	"mov " R(u) ", #0\n\t"                                                                          \
	"str " R(u) ", [" R(t) ", #" S(SCU_RTCIF_OFF) "]\n"                                              \
	"92:\tb 92b\n"
