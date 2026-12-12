/* SPDX-License-Identifier: MIT */
/* What jazelle_handlers.S reads (jazelle_vm.c, jazelle_selftest.c): keep its ST_ offsets in
   step. */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct jazelle_vm_state {
	uint32_t jmcr_on;
	volatile uint32_t jmcr_now; /* what the VM last asked for: the spill puts it back */
	uint32_t array;
	void (*null)(void);
	void (*bounds)(void);
	void (*fatal)(int reason, uint32_t lr);
	volatile uint32_t config_calls, disabled, spills, nulls, bounds_count;
};

_Static_assert(offsetof(struct jazelle_vm_state, jmcr_now) == 4, "ST_JMCR_NOW");
_Static_assert(offsetof(struct jazelle_vm_state, fatal) == 20, "ST_FATAL");
_Static_assert(offsetof(struct jazelle_vm_state, bounds_count) == 40, "ST_BOUNDS_COUNT");

extern struct jazelle_vm_state hal_jazelle_vm_state;
