/* SPDX-License-Identifier: MIT */
/* platform/cpu's policy: requests, the governor switch and the counts (D70). */
#include <string.h>

#include "../lib/check.h"
#include "cpu_policy.h"

static void test_requests(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 0);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);
	CHECK(cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_52M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	CHECK(cpu_policy_request(&p, CPU_CLIENT_JAVA, CPU_LEVEL_104M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_104M);
	/* The highest request wins; dropping it falls back to the next one, not to the lowest. */
	CHECK(cpu_policy_request(&p, CPU_CLIENT_JAVA, CPU_LEVEL_6M5));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	/* A client's request replaces its own earlier one. */
	CHECK(cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_208M));
	CHECK(cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_52M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	CHECK(cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_6M5));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);

	CHECK(!cpu_policy_request(&p, CPU_CLIENTS, CPU_LEVEL_208M));
	CHECK(!cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVELS));
	CHECK(!cpu_policy_request(&p, (enum cpu_client)-1, CPU_LEVEL_208M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);
}

static void test_switch(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 0);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_52M);
	p.on = false;
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_208M);
	p.on = true;
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	/* Requests made while off count once it is on again. */
	p.on = false;
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_6M5);
	p.on = true;
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);
}

static void test_counts(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 1000);
	CHECK(p.stats.since_us == 1000);
	cpu_policy_account(&p, CPU_LEVEL_6M5, 3, 4000, 5);
	cpu_policy_account(&p, CPU_LEVEL_6M5, 2, 1000, 9);
	cpu_policy_account(&p, CPU_LEVEL_52M, 1, 200, 1);
	cpu_policy_account(&p, CPU_LEVEL_208M, 0, 300, 0);
	CHECK(p.stats.level[CPU_LEVEL_6M5].wait_us == 5000);
	CHECK_INT(p.stats.level[CPU_LEVEL_6M5].waits, 2);
	CHECK_INT(p.stats.level[CPU_LEVEL_6M5].worst_down_us, 3);
	CHECK_INT(p.stats.level[CPU_LEVEL_6M5].worst_up_us, 9);
	CHECK_INT(p.stats.level[CPU_LEVEL_52M].waits, 1);
	CHECK_INT(p.stats.level[CPU_LEVEL_208M].waits, 1);
	/* A wait at 208 MHz changes no clock. */
	CHECK_INT(p.stats.switches, 3);
	/* An out-of-range level is counted as 208 MHz, never outside the table. */
	cpu_policy_account(&p, CPU_LEVELS, 0, 1, 0);
	CHECK_INT(p.stats.level[CPU_LEVEL_208M].waits, 2);

	cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	cpu_policy_reset(&p, 7000);
	CHECK(p.stats.since_us == 7000);
	CHECK_INT(p.stats.switches, 0);
	CHECK(p.stats.level[CPU_LEVEL_6M5].wait_us == 0);
	/* A reset of the counts keeps the requests. */
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
}

static void test_names(void) {
	CHECK_STR(cpu_level_name(CPU_LEVEL_6M5), "6.5");
	CHECK_STR(cpu_level_name(CPU_LEVEL_208M), "208");
	CHECK_STR(cpu_level_name(CPU_LEVELS), "?");
	CHECK_STR(cpu_client_name(CPU_CLIENT_L1), "l1");
	CHECK_STR(cpu_client_name(CPU_CLIENTS), "?");
}

int main(void) {
	test_requests();
	test_switch();
	test_counts();
	test_names();
	return check_result("test_cpu");
}
