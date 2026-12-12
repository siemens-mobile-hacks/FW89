/* SPDX-License-Identifier: MIT */
/* Jazelle DBX for the Java VM (hal/include/hal/jazelle_vm.h). */
#include <stddef.h>
#include <stdint.h>

#include <hal/jazelle_vm.h>
#include <hal/os.h>

#include "jazelle_vm_state.h"

struct jazelle_vm_state hal_jazelle_vm_state = {
        .jmcr_on = HAL_JAZELLE_VM_JMCR,
        .array = HAL_JAZELLE_VM_ARRAY,
};

static volatile bool started;

static void set_jmcr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c2, c0, 0" : : "r"(v) : "memory");
}

static void set_joscr(uint32_t v) {
	__asm__ volatile("mcr p14, 7, %0, c1, c0, 0" : : "r"(v) : "memory");
}

bool hal_jazelle_present(void) {
	uint32_t v;
	__asm__ volatile("mrc p14, 7, %0, c0, c0, 0" : "=r"(v));
	return v != 0;
}

void hal_jazelle_vm_init(const struct hal_jazelle_vm_targets *targets) {
	hal_jazelle_vm_state.null = targets->null;
	hal_jazelle_vm_state.bounds = targets->bounds;
	hal_jazelle_vm_state.fatal = targets->fatal;
}

void hal_jazelle_vm_start(void) {
	struct jazelle_vm_state *s = &hal_jazelle_vm_state;
	s->config_calls = s->disabled = s->spills = s->nulls = s->bounds_count = 0;
	hal_irqstate_t irq = hal_irq_save();
	started = true;
	s->jmcr_now = s->jmcr_on;
	set_joscr(0);
	set_jmcr(s->jmcr_now);
	hal_irq_restore(irq);
}

void hal_jazelle_vm_stop(void) {
	hal_irqstate_t irq = hal_irq_save();
	started = false;
	hal_jazelle_vm_state.jmcr_now = 0;
	set_jmcr(0);
	hal_irq_restore(irq);
}

void hal_jazelle_vm_preempt(void) {
	hal_irqstate_t irq = hal_irq_save();
	if (started) {
		hal_jazelle_vm_state.jmcr_now = hal_jazelle_vm_state.jmcr_on & ~1u;
		set_jmcr(hal_jazelle_vm_state.jmcr_now);
	}
	hal_irq_restore(irq);
}

void hal_jazelle_vm_resume(void) {
	hal_irqstate_t irq = hal_irq_save();
	if (started) {
		hal_jazelle_vm_state.jmcr_now = hal_jazelle_vm_state.jmcr_on;
		set_jmcr(hal_jazelle_vm_state.jmcr_now);
	}
	hal_irq_restore(irq);
}

bool hal_jazelle_vm_started(void) {
	return started;
}

void hal_jazelle_vm_stats(struct hal_jazelle_vm_stats *out) {
	const struct jazelle_vm_state *s = &hal_jazelle_vm_state;
	out->config_calls = s->config_calls;
	out->disabled = s->disabled;
	out->spills = s->spills;
	out->nulls = s->nulls;
	out->bounds = s->bounds_count;
}
