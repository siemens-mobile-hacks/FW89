/* SPDX-License-Identifier: MIT */
/*
 * The first thing a fatal panic does (hal/crash.h): the transmitter off, the SIM's contacts off, the
 * charge gate low. The report takes hundreds of milliseconds, and the PMIC switches off only seconds
 * after it.
 */
#include <nuttx/config.h>

#include <limits.h>
#include <syslog.h>

#include <nuttx/panic_notifier.h>

#include <hal/crash.h>

#include "fw89_crash_stop.h"

static int panic_cb(FAR struct notifier_block *nb, unsigned long action, FAR void *data) {
	(void)nb;
	(void)data;
	if (action != PANIC_KERNEL)
		return 0;
	unsigned int was = hal_crash_stop();
	syslog(LOG_EMERG, "crash: stopped radio=%d sim=%d charge=%d\n",
	        !!(was & HAL_CRASH_RADIO), !!(was & HAL_CRASH_SIM), !!(was & HAL_CRASH_CHARGE));
	return 0;
}

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb, .priority = INT_MAX};

void fw89_crash_stop_initialize(void) {
	panic_notifier_chain_register(&g_panic_nb);
}
