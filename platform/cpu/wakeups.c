/* SPDX-License-Identifier: MIT */
/* The OS's wake-up counts (platform/cpu.h, doc/power-wakeups.md). */
#include <string.h>

#include <hal/os.h>
#include <platform/cpu.h>

_Static_assert(sizeof(((struct cpu_wake *)0)->owner) == sizeof(((struct hal_os_wake *)0)->owner),
        "owner names");

void cpu_wakeups(struct cpu_wakeups *out) {
	struct hal_os_wake w[CPU_WAKE_MAX];
	uint64_t since;
	out->n = hal_os_wakeups(w, CPU_WAKE_MAX, &out->instants, &since);
	out->ms = (hal_time_us() - since) / 1000u;
	for (size_t i = 0; i < out->n; i++) {
		memcpy(out->wake[i].owner, w[i].owner, sizeof(w[i].owner));
		out->wake[i].count = w[i].count;
	}
}

void cpu_wakeups_reset(void) {
	hal_os_wakeups_reset();
}

void cpu_threads(char *out, size_t size) {
	hal_os_threads(out, size);
}

uint32_t cpu_irq_count(unsigned int irq) {
	return hal_os_irq_count(irq);
}
