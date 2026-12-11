/* SPDX-License-Identifier: MIT */
/* The governor on hal/clock (D70). */
#include <errno.h>

#include <hal/boot.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <platform/cpu.h>

#include "cpu_policy.h"

_Static_assert((int)CPU_LEVEL_6M5 == (int)HAL_CLOCK_6M5 && (int)CPU_LEVEL_52M == (int)HAL_CLOCK_52M &&
                (int)CPU_LEVEL_104M == (int)HAL_CLOCK_104M &&
                (int)CPU_LEVEL_208M == (int)HAL_CLOCK_208M && (int)CPU_LEVELS == (int)HAL_CLOCK_LEVELS,
        "platform/cpu.h's levels are hal/clock.h's");

static struct cpu_policy g_policy;
static bool g_ready;

static void ready(void) {
	if (!g_ready) {
		cpu_policy_init(&g_policy, hal_time_us());
		g_ready = true;
	}
}

/* With IRQ masked: switches the running clock when a change of the policy moved it. */
static void apply(enum cpu_level was) {
	enum cpu_level run = cpu_policy_run(&g_policy);

	if (run != was)
		hal_clock_run((enum hal_clock_level)run);
}

void cpu_request(enum cpu_client client, enum cpu_level min) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	enum cpu_level was = cpu_policy_run(&g_policy);
	cpu_policy_request(&g_policy, client, min);
	apply(was);
	hal_irq_restore(state);
}

void cpu_governor_set(bool on) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	cpu_policy_set_on(&g_policy, on);
	hal_irq_restore(state);
}

bool cpu_governor_on(void) {
	return !g_ready || g_policy.on;
}

int cpu_max_set(enum cpu_level max) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	enum cpu_level was = cpu_policy_run(&g_policy);
	bool ok = cpu_policy_set_max(&g_policy, max);
	if (ok)
		apply(was);
	hal_irq_restore(state);
	return ok ? 0 : -EINVAL;
}

enum cpu_level cpu_max(void) {
	return g_ready ? (enum cpu_level)g_policy.max : CPU_LEVEL_208M;
}

void cpu_stats(struct cpu_stats *out) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	*out = g_policy.stats;
	for (int i = 0; i < CPU_CLIENTS; i++)
		out->request[i] = g_policy.request[i];
	out->on = g_policy.on;
	out->max = g_policy.run;
	out->cap = g_policy.max;
	out->now_us = hal_time_us();
	hal_irq_restore(state);
}

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	out->since_us = g_policy.stats.since_us;
	for (int i = 0; i < CPU_LEVELS; i++)
		out->wait_us[i] = g_policy.stats.level[i].wait_us;
	out->max = g_policy.run;
	out->now_us = hal_time_us();
	hal_irq_restore(state);
}

void cpu_stats_reset(void) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	cpu_policy_reset(&g_policy, hal_time_us());
	hal_irq_restore(state);
}

void cpu_clocks(struct cpu_clocks *out) {
	out->cpu_hz = hal_clock_cpu_hz();
	out->ahb_hz = hal_clock_ahb_hz();
	out->fpi1_hz = hal_clock_fpi1_hz();
}

uint32_t cpu_level_hz(enum cpu_level level) {
	return hal_clock_level_hz((enum hal_clock_level)level);
}

void cpu_idle(void) {
	struct hal_clock_wait w;

	ready();
	hal_clock_wait((enum hal_clock_level)cpu_policy_level(&g_policy), &w);
	cpu_policy_account(&g_policy, (enum cpu_level)w.level, w.down_us, w.wait_us, w.up_us);
}
