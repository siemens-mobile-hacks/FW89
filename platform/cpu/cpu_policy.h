/* SPDX-License-Identifier: MIT */
/* The governor's decisions and counts without hardware, for cpu.c and the host tests. */
#pragma once

#include <platform/cpu.h>

struct cpu_policy {
	volatile uint8_t request[CPU_CLIENTS];
	volatile bool on;
	struct cpu_stats stats;
};

void cpu_policy_init(struct cpu_policy *p, uint64_t now_us);
/* Returns false for an unknown client or level. */
bool cpu_policy_request(struct cpu_policy *p, enum cpu_client client, enum cpu_level min);
/* The level of the next wait: the highest request, CPU_LEVEL_208M while the governor is off. */
enum cpu_level cpu_policy_level(const struct cpu_policy *p);
/* One wait at `used` (which may be above the level asked for). */
void cpu_policy_account(struct cpu_policy *p, enum cpu_level used, uint32_t down_us,
        uint32_t wait_us, uint32_t up_us);
void cpu_policy_reset(struct cpu_policy *p, uint64_t now_us);
