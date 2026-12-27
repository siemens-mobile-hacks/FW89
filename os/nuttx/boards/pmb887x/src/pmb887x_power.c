/* SPDX-License-Identifier: MIT */
/*
 * The PMIC, the charger, the battery ADC and the watchdog thread (doc/architecture.md section 5,
 * step 7; doc/hw/watchdog.md, "FW89's policy"; doc/hw/charging.md, "FW89").
 */
#include <nuttx/config.h>

#include <syslog.h>
#include <time.h>

#include <nuttx/kthread.h>

#include <platform/logs.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/watchdog.h>

#include "board_init.h"

/* Above every FW89 thread: only a hang of a registered thread or the kernel stops it. */
#define THREAD_PRIO  220
/* 2048: a warning through syslog took more than 1024 on the owner's S75 (overflow, 2026-12-11). */
#define THREAD_STACK 2048
/* PMIC interrupts are rare; serviced at the input thread's priority. */
#define CHARGER_PRIO  200
#define CHARGER_STACK 2048

#if !defined(CONFIG_PMB887X_SGOLD_FULL) || !defined(CONFIG_FW89_RAMBOOT)
static int charger_thread(int argc, char *argv[]) {
	UNUSED(argc);
	UNUSED(argv);
	for (;;)
		power_charger_service();
	return 0;
}

#endif

#ifdef CONFIG_FW89_WATCHDOG
static int watchdog_thread(int argc, char *argv[]) {
	UNUSED(argc);
	UNUSED(argv);
	/* Absolute deadlines: the wake-up's latency doesn't add up from check to check. */
	struct timespec next;
	clock_gettime(CLOCK_MONOTONIC, &next);
	while (watchdog_check()) {
		struct timespec now;
		next.tv_sec += WATCHDOG_CHECK_MS / 1000u;
		next.tv_nsec += (long)(WATCHDOG_CHECK_MS % 1000u) * 1000000L;
		if (next.tv_nsec >= 1000000000L) {
			next.tv_sec++;
			next.tv_nsec -= 1000000000L;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (now.tv_sec > next.tv_sec || (now.tv_sec == next.tv_sec && now.tv_nsec > next.tv_nsec))
			next = now; /* a stall: no burst of checks to catch up */
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
	}
	/* A switch-off as asked has flushed the log, and the flash takes no more writes. */
	if (!watchdog_shut_down())
		platform_log_last_words();
	return 0;
}
#endif

void pmb887x_watchdog_start(void) {
#ifdef CONFIG_FW89_WATCHDOG
	int ret = kthread_create("watchdog", THREAD_PRIO, THREAD_STACK, watchdog_thread, NULL);
	if (ret < 0)
		syslog(LOG_ERR, "wdt: thread failed: %d\n", ret);
#endif
}

int pmb887x_power_initialize(void) {
#ifndef CONFIG_PMB887X_SGOLD_FULL
	pmic_init();
	if (power_charger_init() == 0) {
		int r = kthread_create("charger", CHARGER_PRIO, CHARGER_STACK, charger_thread, NULL);
		if (r < 0) {
			power_charger_unserviced(r);
			syslog(LOG_ERR, "charger: thread failed: %d\n", r);
		}
	}
	if (power_init() < 0)
		syslog(LOG_ERR, "power: ADC failed\n");
#elif !defined(CONFIG_FW89_RAMBOOT)
	pmic_init();
	/* SGOLD: the PMIC's charger on the boards that charge (doc/hw/sgold-s66-charging.md). */
	if (power_charge_supported() && power_charger_init() == 0) {
		int r = kthread_create("charger", CHARGER_PRIO, CHARGER_STACK, charger_thread, NULL);
		if (r < 0) {
			power_charger_unserviced(r);
			syslog(LOG_ERR, "charger: thread failed: %d\n", r);
		}
	}
#endif
	return 0;
}
