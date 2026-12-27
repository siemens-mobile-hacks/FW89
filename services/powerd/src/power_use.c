/* SPDX-License-Identifier: MIT */
#include "power_use.h"

#ifdef CPU_SCCU_SLEEP
#include <stdio.h>
#include <string.h>

#define USE_MS     3600000u /* while nothing changes */
#define USE_MIN_MS 600000u  /* no summary of a shorter stretch */

static struct {
	uint32_t since;
	struct cpu_snapshot cpu;
	struct cpu_sleep_stats sleep;
	struct power_use_now u;
} last;

/* Appends " name=n"; a list that is full stays as it is. */
static void add(char *list, size_t size, const char *name, uint32_t n) {
	size_t at = strlen(list);
	int len = snprintf(list + at, size - at, " %s=%lu", name, (unsigned long)n);

	if (len < 0 || (size_t)len >= size - at)
		list[at] = '\0';
}

static void refused(const struct cpu_sleep_stats *a, const struct cpu_sleep_stats *z, uint32_t ms,
        void (*say)(const char *line)) {
	char who[80] = "", line[160];

	for (unsigned int i = 0; i < sizeof(z->os_limit) / sizeof(z->os_limit[0]); i++) {
		uint32_t n = z->os_limit[i].n;
		for (unsigned int j = 0; j < sizeof(z->os_limit) / sizeof(z->os_limit[0]); j++)
			if (strcmp(z->os_limit[i].who, a->os_limit[j].who) == 0 && n >= a->os_limit[j].n)
				n -= a->os_limit[j].n;
		/* At least once in ten seconds, or it cost nothing worth a word. */
		if (n > ms / 10000u)
			add(who, sizeof(who), z->os_limit[i].who, n);
	}
	snprintf(line, sizeof(line), "use refused os=%lu wdt=%lu bt=%lu by%s",
	        (unsigned long)(z->short_os - a->short_os), (unsigned long)(z->short_wdt - a->short_wdt),
	        (unsigned long)(z->short_bt - a->short_bt), who[0] ? who : " -");
	say(line);
#ifdef FW89_SGOLD_FULL
	who[0] = '\0';
	for (unsigned int i = 0; i < CPU_SLEEP_BUSY_COUNT; i++)
		if (z->short_busy[i] != a->short_busy[i])
			add(who, sizeof(who), cpu_sleep_busy_name((enum cpu_sleep_busy)i),
			        z->short_busy[i] - a->short_busy[i]);
	snprintf(line, sizeof(line), "use busy%s order=%s late=%lu abandoned=%lu stop=%u",
	        who[0] ? who : " -", cpu_sleep_order(), (unsigned long)z->late, (unsigned long)z->abandoned, z->stop);
	say(line);
#endif
}

void power_use(const struct power_use_now *u, uint32_t now, void (*say)(const char *line)) {
	const uint32_t ms = now - last.since;

	if (u->dark == last.u.dark && u->supplied == last.u.supplied && ms < USE_MS)
		return;
	struct cpu_snapshot cpu;
	struct cpu_sleep_stats z;
	const struct cpu_sleep_stats *a = &last.sleep;
	struct cpu_load load;
	cpu_stats_snapshot(&cpu);
	cpu_sleep_stats(&z);
	if (last.since && ms >= USE_MIN_MS && z.slept_us >= a->slept_us && cpu_load(&last.cpu, &cpu, &load)) {
		char line[160];
		snprintf(line, sizeof(line),
		        "use %lu s screen=%s charger=%s percent=%u>%u sleep=%u%% cpu=%u%% sleeps=%lu radio=%d veto=%x",
		        (unsigned long)(ms / 1000u), last.u.dark ? "off" : "on", last.u.supplied ? "in" : "none",
		        last.u.percent, u->percent, (unsigned)((z.slept_us - a->slept_us) / 10u / ms), load.pct,
		        (unsigned long)(z.sleeps + z.early - a->sleeps - a->early), z.client, z.vetoes);
		say(line);
		refused(a, &z, ms, say);
	}
	last.since = now ? now : 1;
	last.cpu = cpu;
	last.sleep = z;
	last.u = *u;
}
#endif
