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

#ifdef CONFIG_PMB887X_SGOLD_FULL
#include <errno.h>
#include <hal/os.h>

/* The S66 runs at 104 MHz from flash or 26 MHz over the cable (doc/hw/sgold-startup.md).
 * Wait times still drive the normal status widget. No CGU or EBU writes. */
static uint64_t idle_us;

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	irqstate_t flags = up_irq_save();
	*out = (struct cpu_snapshot){
	        .now_us = hal_time_us(),
	        .wait_us = {[CPU_LEVEL_104M] = idle_us},
	        .max = CPU_LEVEL_104M,
	};
	up_irq_restore(flags);
}

enum cpu_level cpu_max(void) {
	return CPU_LEVEL_104M;
}

int cpu_max_set(enum cpu_level max) {
#ifdef CONFIG_FW89_RAMBOOT
	(void)max;
	return -ENOTSUP;
#else
	return max == cpu_max() ? 0 : -ENOTSUP;
#endif
}

void cpu_request(enum cpu_client client, enum cpu_level min) {
	/* Idle never lowers the clock below the running cap. */
	(void)client;
	(void)min;
}
#endif

void up_idle(void) {
	irqstate_t flags = up_irq_save();

#ifdef CONFIG_PMB887X_SGOLD_DIAG
	/* Wait on the cable loader's clock. No SGOLD2 governor on this part. */
#ifdef CONFIG_PMB887X_SGOLD_FULL
	uint64_t start = hal_time_us();
#endif
	__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" : : "r"(0) : "memory");
#ifdef CONFIG_PMB887X_SGOLD_FULL
	idle_us += hal_time_us() - start;
#endif
#else
	cpu_idle();
#endif
	up_irq_restore(flags);
}
