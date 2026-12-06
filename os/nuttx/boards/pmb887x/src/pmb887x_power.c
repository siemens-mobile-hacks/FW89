/* SPDX-License-Identifier: MIT */
/*
 * The PMIC, the battery ADC and the watchdog thread (doc/architecture.md section 5, step 7;
 * doc/hw/watchdog.md, "FW89's policy").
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
#define THREAD_STACK 1024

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
	pmic_init();
	if (power_init() < 0)
		syslog(LOG_ERR, "power: ADC failed\n");
	return ret < 0 ? ret : 0;
}
