/* SPDX-License-Identifier: MIT */
/* The clock governor's policy on SGOLD (platform/cpu/cpu_policy.c): the radio lifts the running clock over
 * the user's cap, as the stocks run while it is on, and leaves the waits low (doc/hw/sgold-s66-clocks.md). */
#include "../lib/check.h"
#include "cpu_policy.h"

int main(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 0);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_26M));
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_26M);
	/* A frame's work has the waits it asks for. */
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_52M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_26M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_208M));
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_208M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_26M);
	/* A dark screen: 104 MHz, but not under a playing video; lit, the cap again. */
	cpu_policy_set_dark(&p, true);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_104M);
	cpu_policy_request(&p, CPU_CLIENT_VIDEO, CPU_LEVEL_208M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_208M);
	cpu_policy_request(&p, CPU_CLIENT_VIDEO, CPU_LEVEL_26M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_52M));
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_26M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_52M);
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_104M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_208M));
	cpu_policy_set_dark(&p, false);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_208M);
	/* Radio off: the user's cap again. */
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_26M));
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_26M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_26M);
	return check_result("test_cpu_sgold_radio");
}
