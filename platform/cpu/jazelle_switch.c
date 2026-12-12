/* SPDX-License-Identifier: MIT */
/* Jazelle DBX for the Java VM: services/java's switch (platform/jazelle.h, hal/jazelle_vm.h). */
#include <hal/jazelle_vm.h>
#include <platform/jazelle.h>

_Static_assert(sizeof(struct jazelle_vm_stats) == sizeof(struct hal_jazelle_vm_stats),
        "jazelle_vm_stats");

void jazelle_vm_init(void (*null_thrower)(void), void (*bounds_thrower)(void),
        void (*fatal)(int reason, uint32_t lr)) {
	const struct hal_jazelle_vm_targets t = {
	        .null = null_thrower, .bounds = bounds_thrower, .fatal = fatal};
	hal_jazelle_vm_init(&t);
}

void jazelle_vm_start(void) {
	hal_jazelle_vm_start();
}

void jazelle_vm_stop(void) {
	hal_jazelle_vm_stop();
}

void jazelle_vm_preempt(void) {
	hal_jazelle_vm_preempt();
}

void jazelle_vm_resume(void) {
	hal_jazelle_vm_resume();
}

bool jazelle_vm_started(void) {
	return hal_jazelle_vm_started();
}

void jazelle_vm_stats(struct jazelle_vm_stats *out) {
	struct hal_jazelle_vm_stats s;
	hal_jazelle_vm_stats(&s);
	out->config_calls = s.config_calls;
	out->disabled = s.disabled;
	out->spills = s.spills;
	out->nulls = s.nulls;
	out->bounds = s.bounds;
}

bool jazelle_present(void) {
	return hal_jazelle_present();
}

const char *jazelle_vm_fatal_name(int reason) {
	switch (reason) {
	case HAL_JAZELLE_VM_FATAL_IMPDEP1: return "impdep1 (0xfe) outside a spill";
	case HAL_JAZELLE_VM_FATAL_IMPDEP2: return "impdep2 (0xff)";
	case HAL_JAZELLE_VM_FATAL_UNUSED: return "special handler +0x408";
	case HAL_JAZELLE_VM_FATAL_PREFETCH: return "prefetch abort inside a bytecode";
	case HAL_JAZELLE_VM_FATAL_SPILL: return "BXJ did not enter Jazelle state to spill";
	default: return "unknown";
	}
}
