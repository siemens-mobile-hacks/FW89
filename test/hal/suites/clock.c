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
#include <hal/sccu.h>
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

	/* The wait has to start well inside a tick, by the STM: an emulator its host holds up between
	 * the edge and the wait finds the next tick pending, and that is tried again. The handler's
	 * count and clock are read as soon as IRQ is unmasked, before the TAP lines take their time on
	 * the serial port and more ticks come. */
	bool edge = false, regs = false;
	uint32_t before = 0, during = 0, after = 0, after_hz = 0, late = 0;

	for (int attempt = 0; attempt < 5; attempt++) {
		edge = tick_edge();
		if (!edge)
			break;
		uint32_t at_edge = hal_stm_us();
		hal_irqstate_t state = hal_irq_save();
		before = ticks;
		late = hal_stm_us() - at_edge;
		if (late > TICK_US / 4) {
			hal_irq_restore(state);
			continue;
		}
		hal_clock_wait(level, &w);
		regs = CGU_CON1 == con1 && CGU_CON2 == con2 && (EBU_SDRMREF(0) & ~0xE00u) == ref;
		during = ticks;
		hal_irq_restore(state);
		after = ticks;
		after_hz = handler_hz;
		break;
	}
	if (!tap_ok(edge, "%s: GPTU0 ticks", name))
		return;
	if (!tap_ok(late <= TICK_US / 4, "%s: the wait started within a quarter tick", name))
		tap_diag("%s: %u us after the edge", name, (unsigned)late);

	tap_eq_u32("level used", level, w.level);
	tap_ok(regs, "%s: CGU_CON1, CGU_CON2 and EBU_SDRMREF0 as before", name);
	tap_ok(during == before, "%s: no handler ran before the clock was back", name);
	if (!tap_ok(after == before + 1 && after_hz == run_hz,
	            "%s: the interrupt's handler ran afterwards at %u MHz", name,
	            (unsigned)(run_hz / 1000000u)))
		tap_diag("%s: %u handlers, the last at %u Hz", name, (unsigned)(after - before),
		        (unsigned)after_hz);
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

#define CON2_CPU_EBU (CGU_CON2_CPU_DIV_EN | CGU_CON2_CPU_DIV | CGU_CON2_EBU_CLKSEL)
#define OSC_PHASE2   (CGU_OSC_PHASE2_POWER_UP | CGU_OSC_PHASE2_BYPASS_N)

static void fill(uint32_t seed) {
	for (uint32_t i = 0; i < PATTERN_WORDS; i++)
		pattern[i] = i * 0x9E3779B9u ^ seed;
	hal_dcache_clean(pattern, sizeof(pattern));
}

static bool kept(uint32_t seed) {
	bool same = true;

	hal_dcache_invalidate(pattern, sizeof(pattern));
	for (uint32_t i = 0; i < PATTERN_WORDS; i++)
		same &= pattern[i] == (i * 0x9E3779B9u ^ seed);
	return same;
}

/*
 * The running clock's caps (clocks.md "The running clock"): 104 MHz is the stock S68/S75's state
 * (CGU_CON1 0x00220002, the EBU on the AHB, PHASE2 off), 52 MHz that with the CPU divider / 2;
 * no peripheral clock changes, and the waits come back to the cap.
 */
static void test_capped(void) {
	uint32_t con1 = CGU_CON1, con2 = CGU_CON2, con3 = CGU_CON3, osc = CGU_OSC;
	uint32_t fpi1 = hal_clock_fpi1_hz();

	fill(0x104);
	hal_clock_run(HAL_CLOCK_104M);
	tap_eq_u32("capped at 104 MHz", 104000000, hal_clock_cpu_hz());
	tap_eq_u32("104: AHB 104 MHz", 104000000, hal_clock_ahb_hz());
	tap_eq_u32("104: CGU_CON1 is the stock S75's", 0x00220002, CGU_CON1);
	tap_eq_u32("104: CGU_CON2 EBU on the AHB, no divider", CGU_CON2_EBU_CLKSEL_AHB,
	        CGU_CON2 & CON2_CPU_EBU);
	tap_eq_u32("104: CGU_CON2's other fields", con2 & ~CON2_CPU_EBU, CGU_CON2 & ~CON2_CPU_EBU);
	tap_eq_u32("104: CGU_OSC PHASE2 off, the rest as before", osc & ~OSC_PHASE2, CGU_OSC);
	tap_eq_u32("104: CGU_CON3 as before", con3, CGU_CON3);
	tap_eq_u32("104: FPI1 as before", fpi1, hal_clock_fpi1_hz());
	tap_ok((EBU_CON & BIT(26)) == 0, "104: EBU_CON SDCMSEL clear");
	tap_ok((SCU_EBUCLC2 & BIT(0)) == 0, "104: SCU_EBUCLC2 released");
	tap_ok(kept(0x104), "104: SDRAM keeps its contents across the switch");
	test_level(HAL_CLOCK_104M, "104 MHz cap, plain wait", 104000000u);
	test_level(HAL_CLOCK_52M, "104 MHz cap, 52 MHz wait", 104000000u);
	test_level(HAL_CLOCK_6M5, "104 MHz cap, 6.5 MHz wait", 104000000u);

	hal_clock_run(HAL_CLOCK_52M);
	tap_eq_u32("capped at 52 MHz", 52000000, hal_clock_cpu_hz());
	tap_eq_u32("52: CGU_CON1 as at 104", 0x00220002, CGU_CON1);
	tap_eq_u32("52: CGU_CON2 the S75's light idle divider", CGU_CON2_CPU_DIV_EN |
	        (1u << CGU_CON2_CPU_DIV_SHIFT) | CGU_CON2_EBU_CLKSEL_AHB, CGU_CON2 & CON2_CPU_EBU);
	tap_eq_u32("52: FPI1 as before", fpi1, hal_clock_fpi1_hz());
	test_level(HAL_CLOCK_52M, "52 MHz cap, plain wait", 52000000u);
	test_level(HAL_CLOCK_6M5, "52 MHz cap, 6.5 MHz wait", 52000000u);
	hal_clock_run(HAL_CLOCK_104M);
	tap_eq_u32("52 to 104", 104000000, hal_clock_cpu_hz());

	fill(0x208);
	hal_clock_run(HAL_CLOCK_208M);
	tap_eq_u32("cap lifted", 208000000, hal_clock_cpu_hz());
	tap_eq_u32("208: CGU_CON1 as at boot", con1, CGU_CON1);
	tap_eq_u32("208: CGU_CON2 the stock's 0x120 (EBU on the PLL)",
	        CGU_CON2_EBU_CLKSEL_PLL | (1u << CGU_CON2_CPU_DIV_SHIFT), CGU_CON2 & CON2_CPU_EBU);
	tap_eq_u32("208: CGU_OSC as at boot", osc, CGU_OSC);
	tap_ok((SCU_EBUCLC2 & BIT(0)) != 0, "208: SCU_EBUCLC2 requested");
	tap_ok((EBU_CON & BIT(26)) == 0, "208: EBU_CON SDCMSEL clear");
	tap_ok(kept(0x208), "208: SDRAM keeps its contents across the switch");
	test_level(HAL_CLOCK_6M5, "208 MHz again, 6.5 MHz wait", 208000000u);
	hal_clock_run(HAL_CLOCK_52M);
	tap_eq_u32("208 to 52 at once", 52000000, hal_clock_cpu_hz());
	hal_clock_run(HAL_CLOCK_208M);
	tap_eq_u32("52 to 208 at once", 208000000, hal_clock_cpu_hz());
}

/* The CGU's interrupt, raised by software: counted, and its request cleared (clocks.md fact 51). */
static void test_lock_watch(void) {
	hal_sccu_lock_watch();
	tap_eq_u32("PLL lock never lost", 0, hal_sccu_lock_lost());
	CGU_SRC |= MOD_SRC_SETR;
	uint32_t t = STM_TIM0;
	while (STM_TIM0 - t < 1000 && hal_sccu_lock_lost() == 0)
		;
	tap_eq_u32("a CGU interrupt counted once", 1, hal_sccu_lock_lost());
	tap_ok((CGU_SRC & (MOD_SRC_SRR | MOD_SRC_SRE)) == MOD_SRC_SRE, "its request cleared");
}

HALTEST_SUITE(clock) {
	tap_ok((EBU_CON & BIT(26)) == 0, "boot: EBU_CON SDCMSEL clear, as the stock at 208 MHz");
	test_hz();
	tick_start();
	test_level(HAL_CLOCK_208M, "208 MHz", 208000000u);
	test_level(HAL_CLOCK_104M, "104 MHz", 208000000u);
	test_level(HAL_CLOCK_52M, "52 MHz", 208000000u);
	test_level(HAL_CLOCK_6M5, "6.5 MHz", 208000000u);
	test_pending();
	test_capped();
	test_lock_watch();
	tick_stop();
	tap_eq_u32("hal_clock_cpu_hz afterwards", 208000000, hal_clock_cpu_hz());
}
