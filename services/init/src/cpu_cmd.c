/* SPDX-License-Identifier: MIT */
/*
 * fw89 cpu-info [reset|threads]: the CPU clock governor's counts since boot or the last reset (D70).
 * fw89 governor on|off: the governor's runtime switch, for the owner's battery A/B test.
 * fw89 cpu max [208|104|52]: the running clock's cap (D65), until the next start; Settings >
 * Processor keeps one. Without a value, prints it.
 *
 * Serial lines, matched by test/emu/cpu_test.py:
 *   cpu-info: governor=<on|off> ms=<since> switches=<n> worst_down_us=<n> worst_up_us=<n>
 *   cpu-info: level=<6.5|52|104|208> mhz=<f> waits=<n> ms=<waiting> pct=<of the time>
 *             down_us=<worst> up_us=<worst>
 *   cpu-info: level=sccu sleeps=<n> early=<n> frames=<n> ms=<asleep> pct=<of the time>
 *             (the SCCU sleep, D86)
 *   cpu-info: running ms=<not waiting> pct=<n> mhz=<the running clock: the cap, or the SIM's lift>
 *   cpu-info: clock cap=<208|104|52> run=<208|104|52> cpu_mhz=<n> ahb_mhz=<n> fpi1_mhz=<n>
 *             pll_lost=<n>  (the CGU's clocks as they are now; the PLL's losses of lock)
 *   cpu-info: flash load_irq_off_us=<longest since the start> load_restarts=<n>
 *             (interrupts off while a flash buffer is loaded, doc/hw/nor-flash.md fact 39)
 *   cpu-info: request audio=<level|-> l1=... java=... sim=...   (each client's floor for the
 *             waits; sim's lifts the running clock too)
 *   cpu-info: reset
 *   cpu-info: threads <name>=<percent> ...   (`cpu-info threads`: the busiest since the last call or
 *             audiod's last report)
 *   governor: <on|off>
 *   cpu-hold: <n> x <n> ms at <priority>   (`cpu-hold MS [EVERY_MS [COUNT [PRIORITY]]]`, when it is
 *             over: a thread above audiod's keeps the CPU that long, as a slow driver would; one
 *             below the UI's may for longer than a second, as a copy does)
 *   cpu: max=<208|104|52> cpu_mhz=<n> ahb_mhz=<n>
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <platform/cpu.h>

#include "debug_cmd.h"

static unsigned int pct(uint64_t part, uint64_t whole) {
	return whole ? (unsigned int)(part * 100 / whole) : 0;
}

static unsigned long mhz(uint32_t hz) {
	return (unsigned long)((hz + 500000) / 1000000);
}

int cpu_info_cmd(int argc, char *argv[]) {
	struct cpu_stats s;
	uint32_t worst_down = 0, worst_up = 0;
	uint64_t waiting = 0;

	if (argc == 2 && strcmp(argv[1], "reset") == 0) {
		cpu_stats_reset();
		printf("cpu-info: reset\n");
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "threads") == 0) {
		char threads[160];
		cpu_threads(threads, sizeof(threads));
		printf("cpu-info: threads %s\n", threads);
		return 0;
	}
	cpu_stats(&s);
	uint64_t total = s.now_us - s.since_us;
	for (int i = 0; i < CPU_LEVELS; i++) {
		waiting += s.level[i].wait_us;
		if (i != s.max) {
			worst_down = s.level[i].worst_down_us > worst_down ? s.level[i].worst_down_us : worst_down;
			worst_up = s.level[i].worst_up_us > worst_up ? s.level[i].worst_up_us : worst_up;
		}
	}
	printf("cpu-info: governor=%s ms=%llu switches=%lu worst_down_us=%lu worst_up_us=%lu\n",
	        s.on ? "on" : "off", (unsigned long long)(total / 1000), (unsigned long)s.switches,
	        (unsigned long)worst_down, (unsigned long)worst_up);
	for (int i = 0; i < CPU_LEVELS; i++) {
		const struct cpu_level_stats *l = &s.level[i];
		uint32_t hz = cpu_level_hz((enum cpu_level)i);

		printf("cpu-info: level=%s mhz=%lu.%lu waits=%lu ms=%llu pct=%u down_us=%lu up_us=%lu\n",
		        cpu_level_name((enum cpu_level)i), (unsigned long)(hz / 1000000),
		        (unsigned long)(hz / 100000 % 10), (unsigned long)l->waits,
		        (unsigned long long)(l->wait_us / 1000), pct(l->wait_us, total),
		        (unsigned long)l->worst_down_us, (unsigned long)l->worst_up_us);
	}
#ifdef CPU_SCCU_SLEEP
	struct cpu_sleep_stats z;
	cpu_sleep_stats(&z);
	printf("cpu-info: level=sccu sleeps=%lu early=%lu frames=%lu ms=%llu pct=%u\n",
	        (unsigned long)z.sleeps, (unsigned long)z.early, (unsigned long)z.frames,
	        (unsigned long long)(z.slept_us / 1000), pct(z.slept_us, total));
	waiting += z.slept_us;
#endif
	uint64_t running = total > waiting ? total - waiting : 0;
	printf("cpu-info: running ms=%llu pct=%u mhz=%lu\n", (unsigned long long)(running / 1000),
	        pct(running, total), (unsigned long)(cpu_level_hz((enum cpu_level)s.max) / 1000000));
	struct cpu_clocks c;
	cpu_clocks(&c);
	printf("cpu-info: clock cap=%s run=%s cpu_mhz=%lu ahb_mhz=%lu fpi1_mhz=%lu pll_lost=%lu\n",
	        cpu_level_name((enum cpu_level)s.cap), cpu_level_name((enum cpu_level)s.max),
	        mhz(c.cpu_hz), mhz(c.ahb_hz), mhz(c.fpi1_hz), (unsigned long)c.pll_lost);
	printf("cpu-info: flash load_irq_off_us=%lu load_restarts=%lu\n", (unsigned long)c.flash_load_us,
	        (unsigned long)c.flash_load_restarts);
	printf("cpu-info: request");
	for (int i = 0; i < CPU_CLIENTS; i++)
		printf(" %s=%s", cpu_client_name((enum cpu_client)i),
		        s.request[i] == CPU_LEVEL_6M5 ? "-" : cpu_level_name((enum cpu_level)s.request[i]));
	printf("\n");
	return 0;
}

int cpu_cmd(int argc, char *argv[]) {
	static const enum cpu_level caps[] = {CPU_LEVEL_208M, CPU_LEVEL_104M, CPU_LEVEL_52M,
	        CPU_LEVEL_6M5}; /* 26 MHz on SGOLD; cpu_max_set() refuses it elsewhere */

	if (argc < 2 || strcmp(argv[1], "max") != 0 || argc > 3) {
		printf("cpu: usage cpu max [208|104|52] (SGOLD: also 26)\n");
		return -1;
	}
	if (argc == 3) {
		unsigned i = 0;
		while (i < sizeof(caps) / sizeof(caps[0]) && strcmp(argv[2], cpu_level_name(caps[i])))
			i++;
		if (i == sizeof(caps) / sizeof(caps[0]) || cpu_max_set(caps[i]) < 0) {
			printf("cpu: usage cpu max [208|104|52] (SGOLD: also 26)\n");
			return -1;
		}
	}
	struct cpu_clocks c;
	cpu_clocks(&c);
	printf("cpu: max=%s cpu_mhz=%lu ahb_mhz=%lu\n", cpu_level_name(cpu_max()), mhz(c.cpu_hz),
	        mhz(c.ahb_hz));
	return 0;
}

int governor_cmd(int argc, char *argv[]) {
	if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0))
		cpu_governor_set(strcmp(argv[1], "on") == 0);
	else if (argc != 1) {
		printf("governor: usage governor [on|off]\n");
		return -1;
	}
	printf("governor: %s\n", cpu_governor_on() ? "on" : "off");
	return 0;
}

#define HOLD_PRIORITY 205 /* above audiod, input and the charger, below the pager and power */
#define UI_PRIORITY   100

static struct {
	unsigned int ms, every, count;
} hold;

static void *hold_main(void *arg) {
	(void)arg;
	for (unsigned int i = 0; i < hold.count; i++) {
		struct timespec a, b;

		clock_gettime(CLOCK_MONOTONIC, &a);
		do
			clock_gettime(CLOCK_MONOTONIC, &b);
		while ((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 < (long)hold.ms);
		usleep((hold.every - hold.ms) * 1000);
	}
	return NULL;
}

int cpu_hold_cmd(int argc, char *argv[]) {
	hold.ms = argc > 1 ? (unsigned int)atoi(argv[1]) : 0;
	hold.every = argc > 2 ? (unsigned int)atoi(argv[2]) : 1000;
	hold.count = argc > 3 ? (unsigned int)atoi(argv[3]) : 1;
	int priority = argc > 4 ? atoi(argv[4]) : HOLD_PRIORITY;
	if (!hold.ms || hold.ms >= hold.every || priority < 1 || priority > HOLD_PRIORITY ||
	    (hold.ms > 1000 && priority >= UI_PRIORITY)) {
		printf("cpu-hold: usage cpu-hold MS [EVERY_MS [COUNT [PRIORITY]]]\n");
		return -1;
	}
	struct sched_param prio = {.sched_priority = priority};
	pthread_attr_t attr;
	pthread_t thread;

	pthread_attr_init(&attr);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedparam(&attr, &prio);
	int err = pthread_create(&thread, &attr, hold_main, NULL);

	pthread_attr_destroy(&attr);
	if (err) {
		printf("cpu-hold: FAIL %d\n", err);
		return -1;
	}
	pthread_join(thread, NULL);
	printf("cpu-hold: %u x %u ms at %d\n", hold.count, hold.ms, priority);
	return 0;
}

/*
 * fw89 wakeups [reset]: the OS's wake-ups since boot or the last reset (doc/power-wakeups.md).
 *   wakeups: ms=<n> instants=<ticks in which a timer expired>
 *   wakeups: timer <owner>=<count>   (a task's name, w:<worker address>, f:<timer function>)
 *   wakeups: irq <VIC source>=<count>
 */
int wakeups_cmd(int argc, char *argv[]) {
	static struct cpu_wakeups w;

	if (argc == 2 && strcmp(argv[1], "reset") == 0) {
		cpu_wakeups_reset();
		printf("wakeups: reset\n");
		return 0;
	}
	cpu_wakeups(&w);
	printf("wakeups: ms=%llu instants=%lu\n", (unsigned long long)w.ms, (unsigned long)w.instants);
	for (size_t i = 0; i < w.n; i++)
		printf("wakeups: timer %s=%lu\n", w.wake[i].owner, (unsigned long)w.wake[i].count);
	for (unsigned int irq = 1; irq < 256; irq++) {
		uint32_t n = cpu_irq_count(irq);
		if (n)
			printf("wakeups: irq %u=%lu\n", irq, (unsigned long)n);
	}
	return 0;
}
