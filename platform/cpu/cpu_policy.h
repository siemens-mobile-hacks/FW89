/* SPDX-License-Identifier: MIT */
/* The governor's decisions and counts without hardware, for cpu.c and the host tests. */
#pragma once

#include <platform/cpu.h>

struct cpu_policy {
	volatile uint8_t request[CPU_CLIENTS];
	volatile bool on;
	volatile bool dark;     /* the screen is off: cpu_policy_set_dark() */
	volatile uint8_t max;   /* the cap (enum cpu_level) */
	volatile uint8_t run;   /* the running clock: the cap, or the SIM's request above it */
	volatile uint8_t level; /* the next wait's, kept by every change: the idle path only reads it */
	struct cpu_stats stats;
};

void cpu_policy_init(struct cpu_policy *p, uint64_t now_us);
/* Returns false for an unknown client or level. */
bool cpu_policy_request(struct cpu_policy *p, enum cpu_client client, enum cpu_level min);
/* The governor's switch. */
void cpu_policy_set_on(struct cpu_policy *p, bool on);
/* The cap; returns false for a level that isn't a running clock (6.5 MHz or out of range). */
bool cpu_policy_set_max(struct cpu_policy *p, enum cpu_level max);
/* SGOLD: with the screen dark the running clock is 104 MHz at most, unless a client asks for more:
   there is no deep sleep at 208 (doc/sleep.md "The SGOLD phones"). No effect on SGOLD2. */
void cpu_policy_set_dark(struct cpu_policy *p, bool dark);
/* The level of the next wait: the highest request, at most the running clock; the running clock
   while the governor is off. */
enum cpu_level cpu_policy_level(const struct cpu_policy *p);
/* The running clock: the cap, raised to the SIM client's request while it holds one (D70). */
enum cpu_level cpu_policy_run(const struct cpu_policy *p);
/* One wait at `used` (which may be above the level asked for); a switch when below the running
   clock. */
void cpu_policy_account(struct cpu_policy *p, enum cpu_level used, uint32_t down_us,
        uint32_t wait_us, uint32_t up_us);
void cpu_policy_reset(struct cpu_policy *p, uint64_t now_us);
