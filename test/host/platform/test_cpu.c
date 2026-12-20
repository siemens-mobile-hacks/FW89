/* SPDX-License-Identifier: MIT */
/* platform/cpu's policy: requests, the governor switch and the counts (D70). */
#include <string.h>

#include "../lib/check.h"
#include "cpu_policy.h"
#include <platform/sleep_time.h>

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
	cpu_policy_set_on(&p, false);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_208M);
	cpu_policy_set_on(&p, true);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	/* Requests made while off count once it is on again. */
	cpu_policy_set_on(&p, false);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_6M5);
	cpu_policy_set_on(&p, true);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);
}

/* The cap (D65): the waits never go above it, and with the governor off they are at it. */
static void test_max(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 0);
	CHECK_INT(p.max, CPU_LEVEL_208M);
	CHECK(!cpu_policy_set_max(&p, CPU_LEVEL_6M5));
	CHECK(!cpu_policy_set_max(&p, CPU_LEVELS));
	CHECK_INT(p.max, CPU_LEVEL_208M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_104M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_6M5);
	cpu_policy_request(&p, CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_208M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_104M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_52M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	cpu_policy_set_on(&p, false);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	cpu_policy_set_on(&p, true);
	/* Lifting the cap brings the requests back. */
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_208M));
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_208M);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_6M5);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);

	/* A wait at the cap is a plain wait, not a switch. */
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_104M));
	cpu_policy_account(&p, CPU_LEVEL_104M, 0, 100, 0);
	CHECK_INT(p.stats.switches, 0);
	cpu_policy_account(&p, CPU_LEVEL_52M, 0, 100, 0);
	CHECK_INT(p.stats.switches, 1);
}

/* The SIM's request lifts the running clock above a lower cap for its exchange, and only it. */
static void test_sim_lift(void) {
	struct cpu_policy p;

	cpu_policy_init(&p, 0);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_208M);
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_52M));
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_52M);
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_52M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	cpu_policy_request(&p, CPU_CLIENT_SIM, CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_104M);
	/* A wait at the lifted clock is no switch. */
	cpu_policy_account(&p, CPU_LEVEL_104M, 0, 100, 0);
	CHECK_INT(p.stats.switches, 0);
	cpu_policy_request(&p, CPU_CLIENT_SIM, CPU_LEVEL_6M5);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_52M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_52M);
	/* A call's or packet channel's layer 1 lifts the cap the same way. */
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_104M);
	cpu_policy_request(&p, CPU_CLIENT_RADIO, CPU_LEVEL_6M5);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_52M);
	/* Under a higher cap the lift changes nothing but the waits' floor. */
	CHECK(cpu_policy_set_max(&p, CPU_LEVEL_208M));
	cpu_policy_request(&p, CPU_CLIENT_L1, CPU_LEVEL_6M5);
	cpu_policy_request(&p, CPU_CLIENT_SIM, CPU_LEVEL_104M);
	CHECK_INT(cpu_policy_run(&p), CPU_LEVEL_208M);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_104M);
	cpu_policy_set_on(&p, false);
	CHECK_INT(cpu_policy_level(&p), CPU_LEVEL_208M);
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

static void snap(struct cpu_snapshot *s, uint64_t now, uint64_t w65, uint64_t w52, uint64_t w104,
        uint64_t w208) {
	memset(s, 0, sizeof(*s));
	s->max = CPU_LEVEL_208M;
	s->now_us = now;
	s->wait_us[CPU_LEVEL_6M5] = w65;
	s->wait_us[CPU_LEVEL_52M] = w52;
	s->wait_us[CPU_LEVEL_104M] = w104;
	s->wait_us[CPU_LEVEL_208M] = w208;
}

/* The status bar's CPU widget: load and average clock between two snapshots. */
static void test_load(void) {
	struct cpu_snapshot a, b;
	struct cpu_load l;

	/* Idle: 3 % running at 208, the rest waiting at 6.5 -> 6.24 + 6.305 MHz. */
	snap(&a, 1000000, 500, 0, 0, 0);
	snap(&b, 2000000, 500 + 970000, 0, 0, 0);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 3);
	CHECK_INT(l.khz, 12545);
	/* Audio's 52 MHz floor, 34 % busy: 0.34 x 208 + 0.66 x 52 = 105.04 MHz. */
	snap(&b, 2000000, 500, 660000, 0, 0);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 34);
	CHECK_INT(l.khz, 105040);
	/* The governor off: every wait at 208 MHz. */
	snap(&b, 2000000, 500, 0, 0, 900000);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 10);
	CHECK_INT(l.khz, 208000);
	/* Busy all the time; mixed levels. */
	snap(&b, 2000000, 500, 0, 0, 0);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 100);
	CHECK_INT(l.khz, 208000);
	snap(&b, 2000000, 500 + 250000, 250000, 250000, 250000);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 0);
	CHECK_INT(l.khz, 92625);
	/* Rounding: 0.5 % running rounds up, 0.4 % down. */
	snap(&b, 2000000, 500 + 995000, 0, 0, 0);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 1);
	snap(&b, 2000000, 500 + 996000, 0, 0, 0);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 0);
	/* More waiting than time (a clock read early): never above 100 % idle or 208 MHz. */
	snap(&b, 2000000, 500, 0, 0, 2000000);
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 0);
	CHECK_INT(l.khz, 208000);
	/* The SCCU sleep (D86) waits at no clock: 3 % running at 208, 87 % asleep, 10 % at 6.5. */
	snap(&b, 2000000, 500 + 100000, 0, 0, 0);
	b.sleep_us = 870000;
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 3);
	CHECK_INT(l.khz, 6890);
	b.sleep_us = 0;

	/* No time, time backwards, a reset in between: nothing. */
	snap(&b, 1000000, 500, 0, 0, 0);
	CHECK(!cpu_load(&a, &b, &l));
	snap(&b, 999999, 500, 0, 0, 0);
	CHECK(!cpu_load(&a, &b, &l));
	snap(&b, 2000000, 100, 0, 0, 0);
	CHECK(!cpu_load(&a, &b, &l));
	snap(&b, 2000000, 600000, 0, 0, 0);
	b.since_us = 1500000;
	CHECK(!cpu_load(&a, &b, &l));

	/* Capped at 104 MHz: running time counts at 104, never above it. */
	snap(&b, 2000000, 500 + 660000, 0, 0, 0);
	b.max = CPU_LEVEL_104M;
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.pct, 34);
	CHECK_INT(l.khz, 39650); /* 0.34 x 104 + 0.66 x 6.5 */
	snap(&b, 2000000, 500, 0, 0, 0);
	b.max = CPU_LEVEL_52M;
	CHECK(cpu_load(&a, &b, &l));
	CHECK_INT(l.khz, 52000);
}

static void test_names(void) {
	CHECK_STR(cpu_level_name(CPU_LEVEL_6M5), "6.5");
	CHECK_STR(cpu_level_name(CPU_LEVEL_208M), "208");
	CHECK_STR(cpu_level_name(CPU_LEVELS), "?");
	CHECK_STR(cpu_client_name(CPU_CLIENT_L1), "l1");
	CHECK_STR(cpu_client_name(CPU_CLIENT_RADIO), "radio");
	CHECK_STR(cpu_client_name(CPU_CLIENT_VIDEO), "video");
	CHECK_STR(cpu_client_name(CPU_CLIENTS), "?");
}

int main(void) {
	CHECK(!sleep_ref_due(899999999u, 50));
	CHECK(!sleep_ref_due(0, -50));
	CHECK(sleep_ref_due(900000000u, 0));
	CHECK(sleep_ref_due(0, 51));
	CHECK(sleep_ref_due(0, -51));
	CHECK_INT(sleep_rtc_adjust(120000000, 1504), 0);
	CHECK_INT(sleep_rtc_adjust(120000000, 1512), -1001);
	CHECK_INT(sleep_rtc_adjust(120000000, 1496), 1001);
	test_requests();
	test_switch();
	test_max();
	test_sim_lift();
	test_counts();
	test_load();
	test_names();
	return check_result("test_cpu");
}
