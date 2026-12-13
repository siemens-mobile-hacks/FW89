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
#include <hal/clock.h>
#include <hal/os.h>

/* The flash build stays at 104 MHz. The S66 RAM build also offers CPU-only
 * /2 and /4 settings. Invalidate the interval spanning a switch for the status widget. */
static uint64_t idle_us, since_us;
static enum cpu_level running = CPU_LEVEL_104M;

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	irqstate_t flags = up_irq_save();
	*out = (struct cpu_snapshot){
	        .since_us = since_us,
	        .now_us = hal_time_us(),
	        .max = running,
	};
	out->wait_us[running] = idle_us;
	up_irq_restore(flags);
}

enum cpu_level cpu_max(void) {
	return running;
}

int cpu_max_set(enum cpu_level max) {
#ifdef FW89_S66_RAM_104
	if (max != CPU_LEVEL_104M && max != CPU_LEVEL_52M && max != CPU_LEVEL_26M)
		return -ENOTSUP;
	irqstate_t flags = up_irq_save();
	bool ok = hal_s66_set_cpu_mhz(max == CPU_LEVEL_104M ? 104 : max == CPU_LEVEL_52M ? 52 : 26);
	if (ok && running != max) {
		running = max;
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
#endif

void up_idle(void) {
	irqstate_t flags = up_irq_save();

#ifdef CONFIG_PMB887X_SGOLD_DIAG
	/* Keep the selected CPU clock. No SGOLD2 governor on this part. */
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
