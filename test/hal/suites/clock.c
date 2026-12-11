/* SPDX-License-Identifier: MIT */
/*
 * hal/clock.h's idle levels (doc/hw/clocks.md facts 13-19, D70): each level waits for an
 * interrupt from GPTU0 and comes back with the clock registers, SDRAM and its contents as before,
 * and the interrupt's handler runs at 208 MHz once IRQ is unmasked.
 */
#include <stdbool.h>
#include <stdint.h>

#include <pmb887x.h>
#include <hal/boot.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>

#include "../tap.h"

#define TICK                   VIC_GPTU0_SRC6_IRQ
#define FPI2_HZ                26000000u
#define TICK_US                2000u
#define T2A_RELOAD_ON_OVERFLOW 6
#define PATTERN_WORDS          4096u

static volatile uint32_t ticks, handler_hz;
static uint32_t pattern[PATTERN_WORDS];

static void tick_handler(int irq, void *arg) {
	(void)irq;
	(void)arg;
	GPTU_SRC(GPTU0, 6) = MOD_SRC_CLRR | MOD_SRC_SRE;
	handler_hz = hal_clock_cpu_hz();
	ticks++;
}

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

/* Right after a tick, so that the wait lasts about one period. */
static bool tick_edge(void) {
	uint32_t first = ticks, start = hal_stm_us();

	while (ticks == first) {
		hal_pmic_wdt_poll();
		if (hal_stm_us() - start > 4 * TICK_US)
			return false;
	}
	return true;
}

static void test_hz(void) {
	tap_eq_u32("6.5 MHz level", 6500000, hal_clock_level_hz(HAL_CLOCK_6M5));
	tap_eq_u32("52 MHz level", 52000000, hal_clock_level_hz(HAL_CLOCK_52M));
	tap_eq_u32("104 MHz level", 104000000, hal_clock_level_hz(HAL_CLOCK_104M));
	tap_eq_u32("208 MHz level", 208000000, hal_clock_level_hz(HAL_CLOCK_208M));
}

static void test_level(enum hal_clock_level level, const char *name, uint32_t run_hz) {
	uint32_t con1 = CGU_CON1, con2 = CGU_CON2, ref = EBU_SDRMREF(0) & ~0xE00u;
	struct hal_clock_wait w = {0};

	for (uint32_t i = 0; i < PATTERN_WORDS; i++)
		pattern[i] = i * 0x9E3779B9u ^ (uint32_t)level;
	hal_dcache_clean(pattern, sizeof(pattern));

	if (!tap_ok(tick_edge(), "%s: GPTU0 ticks", name))
		return;
	hal_irqstate_t state = hal_irq_save();
	uint32_t before = ticks;
	hal_clock_wait(level, &w);
	bool regs = CGU_CON1 == con1 && CGU_CON2 == con2 && (EBU_SDRMREF(0) & ~0xE00u) == ref;
	uint32_t during = ticks;
	hal_irq_restore(state);

	tap_eq_u32("level used", level, w.level);
	tap_ok(regs, "%s: CGU_CON1, CGU_CON2 and EBU_SDRMREF0 as before", name);
	tap_ok(during == before, "%s: no handler ran before the clock was back", name);
	tap_ok(ticks == before + 1 && handler_hz == run_hz,
	        "%s: the interrupt's handler ran afterwards at %u MHz", name,
	        (unsigned)(run_hz / 1000000u));
	tap_in_range("waited about one tick (us)", w.wait_us, TICK_US / 2, TICK_US * 2);
	tap_diag("%s: down %u us, wait %u us, up %u us", name, (unsigned)w.down_us,
	        (unsigned)w.wait_us, (unsigned)w.up_us);

	hal_dcache_invalidate(pattern, sizeof(pattern));
	bool same = true;
	for (uint32_t i = 0; i < PATTERN_WORDS; i++)
		same &= pattern[i] == (i * 0x9E3779B9u ^ (uint32_t)level);
	tap_ok(same, "%s: SDRAM keeps its contents", name);
}

static void test_pending(void) {
	struct hal_clock_wait w = {0};

	if (!tap_ok(tick_edge(), "pending: GPTU0 ticks"))
		return;
	hal_irqstate_t state = hal_irq_save();
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < TICK_US * 3 / 2)
		hal_pmic_wdt_poll();
	hal_clock_wait(HAL_CLOCK_6M5, &w);
	hal_irq_restore(state);
	tap_in_range("an interrupt already pending ends the wait at once (us)", w.wait_us, 0, 50);
}

/* The running clock capped by the divider alone: the waits come back to the cap, not to 208. */
static void test_capped(void) {
	uint32_t con1 = CGU_CON1;

	hal_clock_run(HAL_CLOCK_104M);
	tap_eq_u32("capped at 104 MHz", 104000000, hal_clock_cpu_hz());
	tap_ok(CGU_CON1 == con1, "capped: CGU_CON1 (the AHB) unchanged");
	test_level(HAL_CLOCK_104M, "104 MHz cap, plain wait", 104000000u);
	test_level(HAL_CLOCK_52M, "104 MHz cap, 52 MHz wait", 104000000u);
	test_level(HAL_CLOCK_6M5, "104 MHz cap, 6.5 MHz wait", 104000000u);
	hal_clock_run(HAL_CLOCK_52M);
	tap_eq_u32("capped at 52 MHz", 52000000, hal_clock_cpu_hz());
	test_level(HAL_CLOCK_6M5, "52 MHz cap, 6.5 MHz wait", 52000000u);
	hal_clock_run(HAL_CLOCK_208M);
	tap_eq_u32("cap lifted", 208000000, hal_clock_cpu_hz());
}

HALTEST_SUITE(clock) {
	test_hz();
	tick_start();
	test_level(HAL_CLOCK_208M, "208 MHz", 208000000u);
	test_level(HAL_CLOCK_104M, "104 MHz", 208000000u);
	test_level(HAL_CLOCK_52M, "52 MHz", 208000000u);
	test_level(HAL_CLOCK_6M5, "6.5 MHz", 208000000u);
	test_pending();
	test_capped();
	tick_stop();
	tap_eq_u32("hal_clock_cpu_hz afterwards", 208000000, hal_clock_cpu_hz());
}
