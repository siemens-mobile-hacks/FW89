/* SPDX-License-Identifier: MIT */
/* The power summary (services/powerd/src/power_use.c): when its lines come and what they say, on the
   SGOLD with the third one. */
#include "../lib/check.h"
#include "power_use.h"

static struct cpu_sleep_stats sleep_stats;
static char lines[4][200];
static unsigned int n_lines;

void cpu_stats_snapshot(struct cpu_snapshot *out) { memset(out, 0, sizeof(*out)); }
bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *out) {
	(void)a, (void)b;
	*out = (struct cpu_load){.pct = 3};
	return true;
}
void cpu_sleep_stats(struct cpu_sleep_stats *out) { *out = sleep_stats; }
#ifdef FW89_SGOLD_FULL
const char *cpu_sleep_order(void) { return "B2"; }
const char *cpu_sleep_busy_name(enum cpu_sleep_busy b) { return b == CPU_SLEEP_BUSY_KEYS ? "keys" : "other"; }
#endif

static void say(const char *line) {
	if (n_lines < 4)
		snprintf(lines[n_lines], sizeof(lines[0]), "%s", line);
	n_lines++;
}

int main(void) {
	struct power_use_now u = {.dark = true, .percent = 80};

	power_use(&u, 1000, say); /* the first call only starts the stretch */
	power_use(&u, 3000000, say);
	CHECK_INT(n_lines, 0);

	sleep_stats = (struct cpu_sleep_stats){.sleeps = 900, .early = 100, .slept_us = 2880000000u, .short_os = 7,
	        .os_limit = {{"watchdog", 400}, {"rare", 3}}};
#ifdef FW89_SGOLD_FULL
	sleep_stats.short_busy[CPU_SLEEP_BUSY_KEYS] = 5;
	sleep_stats.late = 1;
	sleep_stats.stop = CPU_SLEEP_STOP_LATE;
#endif
	u.percent = 79;
	power_use(&u, 3601000, say);
	CHECK_STR(lines[0], "use 3600 s screen=off charger=none percent=80>79 sleep=80% cpu=3% sleeps=1000 radio=0 veto=0");
	CHECK_STR(lines[1], "use refused os=7 wdt=0 bt=0 by watchdog=400");
#ifdef FW89_SGOLD_FULL
	CHECK_INT(n_lines, 3);
	CHECK_STR(lines[2], "use busy keys=5 order=B2 late=1 abandoned=0 stop=1");
#else
	CHECK_INT(n_lines, 2);
#endif

	n_lines = 0;
	u.dark = false; /* a change after less than ten minutes: a new stretch, no lines */
	power_use(&u, 3700000, say);
	CHECK_INT(n_lines, 0);
	u.supplied = true;
	power_use(&u, 4400000, say);
	CHECK(n_lines >= 2);
	CHECK(strstr(lines[0], "use 700 s screen=on charger=none percent=79>79 sleep=0%") != NULL);
	return check_result("test_power_use");
}
