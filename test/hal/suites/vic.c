/* SPDX-License-Identifier: MIT */
/*
 * Interrupt dispatch through the VIC: hal/os.h's hal_irq_* calls and hal_sem_post from an
 * interrupt. Sources are raised by software through their SRC registers, as the bsp's
 * unit/vic/test.c does (doc/hw/interrupts.md fact 9), and by GPTU0 timer T2A overflowing
 * (doc/hw/timers.md fact 5).
 */
#include <stdbool.h>
#include <stdint.h>

#include <pmb887x.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/vic.h>
#include <hal/wdt.h>

#include "../tap.h"

#define SRC_A VIC_SCU_EXTI0_IRQ
#define SRC_B VIC_GPTU0_SRC7_IRQ
#define TICK  VIC_GPTU0_SRC6_IRQ

#define FPI2_HZ                26000000u
#define TICK_US                1000u
#define TICK_COUNT             50u
#define WAIT_US                100000u
#define QUIET_US               2000u
#define T2A_RELOAD_ON_OVERFLOW 6

static volatile uint32_t calls[2];
static volatile int order[4];
static volatile uint32_t order_len;
static volatile int last_irq;
static void *volatile last_arg;
static hal_sem_t sem;

static void src_raise(int irq) {
	if (irq == SRC_A)
		SCU_EXTI0_SRC = MOD_SRC_SRE | MOD_SRC_SETR;
	else
		GPTU_SRC(GPTU0, 7) = MOD_SRC_SRE | MOD_SRC_SETR;
}

static void src_clear(int irq) {
	if (irq == SRC_A)
		SCU_EXTI0_SRC = MOD_SRC_CLRR | MOD_SRC_SRE;
	else
		GPTU_SRC(GPTU0, 7) = MOD_SRC_CLRR | MOD_SRC_SRE;
}

static bool src_pending(int irq) {
	uint32_t src = irq == SRC_A ? SCU_EXTI0_SRC : GPTU_SRC(GPTU0, 7);
	return (src & MOD_SRC_SRR) != 0;
}

static void handler(int irq, void *arg) {
	src_clear(irq);
	calls[irq == SRC_A ? 0 : 1]++;
	if (order_len < sizeof(order) / sizeof(order[0]))
		order[order_len++] = irq;
	last_irq = irq;
	last_arg = arg;
}

static void sem_handler(int irq, void *arg) {
	src_clear(irq);
	hal_sem_post(arg);
}

static void reset_capture(void) {
	calls[0] = calls[1] = 0;
	order_len = 0;
	last_irq = 0;
	last_arg = 0;
}

static bool wait_calls(unsigned i, uint32_t n) {
	uint32_t start = hal_stm_us();

	while (calls[i] < n && hal_stm_us() - start < WAIT_US)
		hal_pmic_wdt_poll();
	return calls[i] >= n;
}

static void quiet(void) {
	hal_udelay(QUIET_US);
}

static void test_arguments(void) {
	tap_ok(hal_irq_attach(0, handler, 0) < 0 && hal_irq_attach(-1, handler, 0) < 0 &&
	                hal_irq_attach(HAL_VIC_SOURCES, handler, 0) < 0,
	        "hal_irq_attach refuses source 0, -1 and %d", HAL_VIC_SOURCES);
	tap_ok(hal_irq_set_prio(SRC_A, HAL_IRQ_PRIO_MIN - 1) < 0 &&
	                hal_irq_set_prio(SRC_A, HAL_IRQ_PRIO_MAX + 1) < 0,
	        "hal_irq_set_prio refuses priorities outside %d..%d", HAL_IRQ_PRIO_MIN,
	        HAL_IRQ_PRIO_MAX);
}

static void test_dispatch(void) {
	static int cookie;

	src_clear(SRC_A);
	reset_capture();
	tap_ok(hal_irq_attach(SRC_A, handler, &cookie) == 0, "hal_irq_attach(SCU EXTI0)");
	hal_irq_enable(SRC_A);
	src_raise(SRC_A);
	tap_ok(wait_calls(0, 1), "a software-raised SCU EXTI0 reaches its handler");
	quiet();
	tap_eq_u32("the handler ran once", 1, calls[0]);
	tap_eq_u32("the handler got its source number", SRC_A, (uint32_t)last_irq);
	tap_ok(last_arg == &cookie, "the handler got its argument");

	reset_capture();
	hal_irq_disable(SRC_A);
	src_raise(SRC_A);
	quiet();
	tap_ok(calls[0] == 0 && src_pending(SRC_A), "hal_irq_disable holds a raised source back");
	hal_irq_enable(SRC_A);
	tap_ok(wait_calls(0, 1), "hal_irq_enable delivers the held-back request");

	reset_capture();
	hal_irqstate_t state = hal_irq_save();
	src_raise(SRC_A);
	quiet();
	bool held = calls[0] == 0;
	hal_irq_restore(state);
	tap_ok(held, "hal_irq_save masks interrupts");
	tap_ok(wait_calls(0, 1), "hal_irq_restore lets the pending interrupt in");
}

/* Raises A and B while IRQ is masked; returns whether they were served in the order first, second.
 */
static bool served_in_order(int prio_a, int prio_b, int first, int second) {
	reset_capture();
	hal_irq_set_prio(SRC_A, prio_a);
	hal_irq_set_prio(SRC_B, prio_b);
	hal_irqstate_t state = hal_irq_save();
	src_raise(SRC_A);
	src_raise(SRC_B);
	hal_irq_restore(state);
	wait_calls(0, 1);
	wait_calls(1, 1);
	return order_len == 2 && order[0] == first && order[1] == second;
}

static void test_priority(void) {
	src_clear(SRC_B);
	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	hal_irq_attach(SRC_A, handler, 0);
	hal_irq_attach(SRC_B, handler, 0);
	hal_irq_enable(SRC_A);
	hal_irq_enable(SRC_B);
	tap_ok(served_in_order(3, 7, SRC_B, SRC_A),
	        "of two pending sources the higher priority runs first");
	tap_ok(served_in_order(HAL_IRQ_PRIO_MAX, HAL_IRQ_PRIO_MIN, SRC_A, SRC_B),
	        "hal_irq_set_prio changes the order");
	hal_irq_disable(SRC_A);
	hal_irq_disable(SRC_B);
	hal_irq_set_prio(SRC_A, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_set_prio(SRC_B, HAL_IRQ_PRIO_DEFAULT);
}

static void test_semaphores(void) {
	hal_sem_init(&sem, 0);
	src_clear(SRC_A);
	hal_irq_attach(SRC_A, sem_handler, &sem);
	hal_irq_enable(SRC_A);
	src_raise(SRC_A);
	tap_ok(hal_sem_timedwait(&sem, 100), "hal_sem_post in a handler wakes hal_sem_timedwait");

	uint64_t start = hal_time_us();
	bool taken = hal_sem_timedwait(&sem, 50);
	uint32_t waited_ms = (uint32_t)((hal_time_us() - start) / 1000);
	tap_ok(!taken, "hal_sem_timedwait times out without a post");
	tap_in_range("the timeout lasts 50 ms", waited_ms, 50, 55);

	hal_sem_post(&sem);
	hal_sem_post(&sem);
	hal_sem_wait(&sem);
	tap_ok(hal_sem_timedwait(&sem, 0) && !hal_sem_timedwait(&sem, 0),
	        "a semaphore counts its posts");
	hal_irq_disable(SRC_A);
	hal_irq_attach(SRC_A, 0, 0);
	hal_sem_destroy(&sem);
}

static volatile uint32_t ticks;

static void tick_handler(int irq, void *arg) {
	(void)irq;
	(void)arg;
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR | MOD_SRC_SRE;
	ticks++;
}

/* The NuttX tick's sequence (doc/hw/timers.md, "Sequence") at TICK_US. */
static void tick_start(void) {
	uint32_t reload = 0u - FPI2_HZ / 1000000u * TICK_US;

	GPTU_CLC(GPTU0) = 1 << MOD_CLC_RMC_SHIFT;
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T012RUN(GPTU0) = 0;
	GPTU_T2CON(GPTU0) = 0;
	GPTU_T2RCCON(GPTU0) = T2A_RELOAD_ON_OVERFLOW << GPTU_T2RCCON_T2AMRC0_SHIFT;
	GPTU_T2RC0(GPTU0) = reload;
	GPTU_T2(GPTU0) = reload;
	GPTU_SRSEL(GPTU0) = GPTU_SRSEL_SSR6_OUV_T2A;
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR | MOD_SRC_SRE;
	hal_irq_attach(TICK, tick_handler, 0);
	hal_irq_enable(TICK);
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ASETR;
}

static void tick_stop(void) {
	GPTU_T012RUN(GPTU0) = GPTU_T012RUN_T2ACLRR;
	hal_irq_disable(TICK);
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR;
	hal_irq_attach(TICK, 0, 0);
}

static void test_timer_interrupt(void) {
	tick_start();
	uint32_t start = hal_stm_us();
	uint32_t first = ticks;
	while (hal_stm_us() - start < TICK_COUNT * TICK_US)
		hal_pmic_wdt_poll();
	uint32_t counted = ticks - first;
	tick_stop();
	tap_in_range("GPTU0 T2A at 1 kHz interrupts 50 times in 50 ms", counted, TICK_COUNT * 9 / 10,
	        TICK_COUNT + 1);
}

HALTEST_SUITE(vic) {
	test_arguments();
	test_dispatch();
	test_priority();
	test_semaphores();
	test_timer_interrupt();
	src_clear(SRC_A);
	src_clear(SRC_B);
}
