/* SPDX-License-Identifier: MIT */
/*
 * The idle thread's body: the governor's wait for interrupt (platform/cpu.h, D70). IRQ stays
 * masked across the wait, so the interrupt that ends it is taken after the clock is back at
 * 208 MHz, as on the stock (doc/hw/clocks.md fact 15).
 */
#include <nuttx/config.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include <platform/cpu.h>

/* SGOLD flash images use platform/cpu's governor on the stock's CPU divider (hal/src/boot/sgold.c);
 * the S66 RAM image keeps its fixed clock and counts its waits here. */
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
#define SGOLD_GOVERNOR
#elif defined(CONFIG_PMB887X_SGOLD_FULL)
#define SGOLD_RAM_STATS
#endif

#ifdef SGOLD_RAM_STATS
#include <errno.h>
#include <hal/boot.h>
#include <hal/clock.h>
#include <hal/os.h>

/* Read the actual source on the guarded 26 MHz fallback and after a
 * rejected transition. Never publish a requested speed as the active one. */
static uint64_t idle_us, since_us;
static enum cpu_level active_clock(void) {
#ifdef FW89_S66_RAM_104
	switch (hal_clock_cpu_hz()) {
		case 26000000:
			return CPU_LEVEL_26M;
		case 52000000:
			return CPU_LEVEL_52M;
		case 208000000:
			return CPU_LEVEL_208M;
	}
#endif
	return CPU_LEVEL_104M;
}

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	irqstate_t flags = up_irq_save();
	*out = (struct cpu_snapshot){
	        .since_us = since_us,
	        .now_us = hal_time_us(),
	        .max = active_clock(),
	};
	out->wait_us[out->max] = idle_us;
	up_irq_restore(flags);
}

/* The Settings page asks for the running clock only. */
void cpu_stats(struct cpu_stats *out) {
	*out = (struct cpu_stats){.max = active_clock(), .cap = active_clock()};
}

enum cpu_level cpu_max(void) {
	return active_clock();
}

void cpu_clocks(struct cpu_clocks *out) {
	out->cpu_hz = hal_clock_cpu_hz();
	out->ahb_hz = hal_clock_ahb_hz();
	out->fpi1_hz = hal_clock_fpi1_hz();
}

int cpu_max_set(enum cpu_level max) {
#ifdef FW89_S66_RAM_104
	if ((unsigned)max >= CPU_LEVELS)
		return -ENOTSUP;
	irqstate_t flags = up_irq_save();
	static const unsigned rates[CPU_LEVELS] = {26, 52, 104, 208};
	enum cpu_level old = active_clock();
	bool ok = old == max || hal_s66_set_cpu_mhz(rates[max]);
	if (old != active_clock()) {
		since_us = hal_time_us();
		idle_us = 0;
	}
	up_irq_restore(flags);
	return ok ? 0 : -EIO;
#else
	return max == cpu_max() ? 0 : -ENOTSUP;
#endif
}

void cpu_request(enum cpu_client client, enum cpu_level min) {
	/* Idle never lowers the clock below the running cap. */
	(void)client;
	(void)min;
}

uint64_t cpu_time_us(void) {
	return hal_time_us();
}
#endif

void up_idle(void) {
	irqstate_t flags = up_irq_save();

#if defined(CONFIG_PMB887X_SGOLD_DIAG) && !defined(SGOLD_GOVERNOR)
	/* Keep the selected CPU clock. */
#ifdef SGOLD_RAM_STATS
	uint64_t start = hal_time_us();
#endif
	__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" : : "r"(0) : "memory");
#ifdef SGOLD_RAM_STATS
	idle_us += hal_time_us() - start;
#endif
#else
	cpu_idle();
#endif
	up_irq_restore(flags);
}
