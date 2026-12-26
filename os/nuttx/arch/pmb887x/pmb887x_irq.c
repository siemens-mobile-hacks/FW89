/* SPDX-License-Identifier: MIT */
/*
 * The PMB887x VIC (doc/hw/interrupts.md). Each source has a VIC_CON register with a priority (0 masks
 * it) and an FIQ route bit. Reading VIC_IRQ_CURRENT returns the winning source and opens a
 * priority frame; writing VIC_IRQ_ACK closes it. NuttX doesn't nest interrupts, so
 * arm_decodeirq() opens one frame per IRQ exception and closes it after the handler ran (the
 * handler clears its source first).
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include <hal/os.h>
#include <hal/stm.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>

#include "arm.h"
#include "arm_internal.h"
#include "chip.h"

#define FIQ_STACK_SIZE 256

_Static_assert(NR_IRQS == VIC_IRQ_COUNT, "VIC source count");

static uint8_t g_prio[NR_IRQS];

void up_irqinitialize(void) {
	PMB887X_MARK("heap and fs ready, vic");
	/* With CONFIG_STACK_COLORATION: the IRQ stack's high-water mark and margin check. */
	arm_color_intstack();
	for (int irq = 0; irq < NR_IRQS; irq++) {
		VIC_CON(irq) = 0;
		g_prio[irq] = HAL_IRQ_PRIO_DEFAULT;
	}
	VIC_IRQ_CON = 0;
	VIC_FIQ_CON = 0;
	/* Close any frame left open before us; acknowledging with no frame open is harmless. */
	for (int i = 0; i < HAL_IRQ_PRIO_MAX; i++) {
		VIC_IRQ_ACK = 1;
		VIC_FIQ_ACK = 1;
	}
#ifndef CONFIG_SUPPRESS_INTERRUPTS
	PMB887X_MARK("vic masked, irq on");
	up_irq_enable();
#endif
}

#ifdef CONFIG_DEBUG_FEATURES
/* An IRQ line held with no source behind it would retake the exception forever, silently. */
#define SPURIOUS_STORM 100000u
static uint32_t g_spurious_run;
#endif

static uint32_t g_irq_count[NR_IRQS];

uint32_t hal_os_irq_count(unsigned int irq) {
	return irq < NR_IRQS ? g_irq_count[irq] : 0;
}

void pmb887x_irq_counts_reset(void) {
	memset(g_irq_count, 0, sizeof(g_irq_count));
}

uint32_t *arm_decodeirq(uint32_t *regs) {
	uint32_t irq = VIC_IRQ_CURRENT & VIC_IRQ_CURRENT_NUM;

	/* 0: the source went away before the read; no frame was opened. */
	if (irq == 0) {
#ifdef CONFIG_DEBUG_FEATURES
		if (++g_spurious_run == SPURIOUS_STORM)
			pmb887x_lowputs("irq: 100000 IRQs in a row with no source in VIC_IRQ_CURRENT\n");
#endif
		return regs;
	}
#ifdef CONFIG_DEBUG_FEATURES
	g_spurious_run = 0;
#endif
	if (irq < NR_IRQS) {
		g_irq_count[irq]++;
		regs = arm_doirq((int)irq, regs);
	}
	VIC_IRQ_ACK = 1;
	return regs;
}

void arm_ack_irq(int irq) {
	UNUSED(irq);
}

void up_enable_irq(int irq) {
	if (irq > 0 && irq < NR_IRQS)
		VIC_CON(irq) = g_prio[irq];
}

void up_disable_irq(int irq) {
	if (irq > 0 && irq < NR_IRQS)
		VIC_CON(irq) = 0;
}

#ifdef CONFIG_ARCH_IRQPRIO
int up_prioritize_irq(int irq, int priority) {
	if (irq <= 0 || irq >= NR_IRQS || priority < HAL_IRQ_PRIO_MIN || priority > HAL_IRQ_PRIO_MAX)
		return -EINVAL;

	irqstate_t flags = up_irq_save();
	g_prio[irq] = (uint8_t)priority;
	if (VIC_CON(irq) & VIC_CON_PRIORITY)
		VIC_CON(irq) = (uint32_t)priority;
	up_irq_restore(flags);
	return OK;
}
#endif

/*
 * FIQ. In a flash image threads run with FIQ open (NuttX patch 0037), and one source is routed to it:
 * the watch over masked interrupts (pmb887x_timer.c), which fires only when no tick came for a
 * while. What must not be interrupted by it either masks FIQ itself: the flash driver's sequences
 * (hal/src/cfi), the crash writer, the switch-off loop. In a RAM boot threads run with FIQ masked:
 * the handler's code and stack may meet paged memory.
 */
static uint64_t g_fiq_stack[FIQ_STACK_SIZE / 8];
static volatile uint32_t g_fiq_count;
static volatile uint32_t g_fiq_source;
static uint32_t g_fiq_reported;

void pmb887x_fiq_init(void) {
	uint32_t cpsr;

	__asm__ volatile("mrs %0, cpsr\n\t"
	                 "msr cpsr_c, %1\n\t"
	                 "mov sp, %2\n\t"
	                 "msr cpsr_c, %0"
	        : "=&r"(cpsr)
	        : "r"(PSR_MODE_FIQ | PSR_I_BIT | PSR_F_BIT), "r"(&g_fiq_stack[FIQ_STACK_SIZE / 8])
	        : "memory");
}

/* For pmb887x_vectors.S. */
uint32_t g_fiq_regs[XCPTCONTEXT_REGS];
uint64_t g_fiq_hang_stack[128];
bool pmb887x_fiq_handler(void);

/* True: the phone hangs. */
bool pmb887x_fiq_handler(void) {
	uint32_t source = VIC_FIQ_CURRENT & VIC_FIQ_CURRENT_NUM;

	if (source == 0)
		return false;
	if (source == PMB887X_WATCH_IRQ) {
		bool hangs = pmb887x_watch_fired();
		VIC_FIQ_ACK = 1;
		return hangs;
	}
	if (source < NR_IRQS)
		VIC_CON(source) = 0;
	g_fiq_source = source;
	g_fiq_count++;
	VIC_FIQ_ACK = 1;
	return false;
}

/* Called from the timer interrupt: FIQ code can't use NuttX's syslog itself. */
void pmb887x_fiq_report(void) {
	uint32_t count = g_fiq_count;

	if (count != g_fiq_reported) {
		g_fiq_reported = count;
		syslog(LOG_WARNING, "FIQ from source %u, masked (%u so far)\n", (unsigned int)g_fiq_source,
		        (unsigned int)count);
	}
}

#ifdef CONFIG_PMB887X_FIQ_SELFTEST
/* Software-set SCU external interrupt 0 routed to FIQ, as the bsp's unit/vic/test.c does. */
void pmb887x_fiq_selftest(void) {
	uint32_t before = g_fiq_count;
	uint32_t cpsr;

	SCU_EXTI0_SRC = MOD_SRC_CLRR;
	VIC_CON(VIC_SCU_EXTI0_IRQ) = 1 | VIC_CON_FIQ;
	SCU_EXTI0_SRC = MOD_SRC_SRE | MOD_SRC_SETR;

	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr & ~PSR_F_BIT) : "memory");
	for (uint32_t start = hal_stm_us(); g_fiq_count == before && hal_stm_us() - start < 1000;)
		;
	__asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");

	SCU_EXTI0_SRC = MOD_SRC_CLRR;
	VIC_CON(VIC_SCU_EXTI0_IRQ) = 0;
	g_fiq_reported = g_fiq_count;
	pmb887x_lowputs(g_fiq_count == before + 1 && g_fiq_source == VIC_SCU_EXTI0_IRQ
	                        ? "FIQ selftest OK\n"
	                        : "FIQ selftest FAIL\n");
}
#endif
