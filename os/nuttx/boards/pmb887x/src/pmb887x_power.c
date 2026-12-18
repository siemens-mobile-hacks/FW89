/* SPDX-License-Identifier: MIT */
/*
 * The PMIC, the charger, the battery ADC and the watchdog thread (doc/architecture.md section 5,
 * step 7; doc/hw/watchdog.md, "FW89's policy"; doc/hw/charging.md, "FW89").
 */
#include <nuttx/config.h>

#include <syslog.h>
#include <unistd.h>

#include <nuttx/kthread.h>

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
	while (watchdog_check())
		usleep(WATCHDOG_CHECK_MS * 1000u);
	return 0;
}
#endif

int pmb887x_power_initialize(void) {
	int ret = 0;

#ifdef CONFIG_FW89_WATCHDOG
	ret = kthread_create("watchdog", THREAD_PRIO, THREAD_STACK, watchdog_thread, NULL);
	if (ret < 0)
		syslog(LOG_ERR, "wdt: thread failed: %d\n", ret);
#endif
#ifndef CONFIG_PMB887X_SGOLD_FULL
	pmic_init();
	if (power_charger_init() == 0) {
		int r = kthread_create("charger", CHARGER_PRIO, CHARGER_STACK, charger_thread, NULL);
		if (r < 0)
			syslog(LOG_ERR, "charger: thread failed: %d\n", r);
	}
	if (power_init() < 0)
		syslog(LOG_ERR, "power: ADC failed\n");
#elif !defined(CONFIG_FW89_RAMBOOT)
	/* SGOLD: the PMIC's charger on the boards that charge (doc/hw/sgold-s66-charging.md). */
	if (power_charge_supported() && power_charger_init() == 0) {
		int r = kthread_create("charger", CHARGER_PRIO, CHARGER_STACK, charger_thread, NULL);
		if (r < 0)
			syslog(LOG_ERR, "charger: thread failed: %d\n", r);
	}
#endif
	return ret < 0 ? ret : 0;
}
