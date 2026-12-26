/* SPDX-License-Identifier: MIT */
/*
 * The first thing a fatal panic or a hang's report does (hal/crash.h): the transmitter off, the SIM's
 * contacts off, the charge gate low. The report takes hundreds of milliseconds, and the PMIC switches off only seconds
 * after it.
 */
#include <nuttx/config.h>

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <syslog.h>

#include <nuttx/panic_notifier.h>

#include <hal/crash.h>

#include "fw89_crash_stop.h"

static bool begun;

int fw89_crash_stop(void) {
	/* A fault in it comes back here as a panic of its own. */
	if (begun)
		return -1;
	begun = true;
	return (int)hal_crash_stop();
}

void fw89_crash_stop_again(void) {
	begun = false;
}

void fw89_crash_stop_text(char *text, size_t size, int was) {
	snprintf(text, size, "crash: stopped radio=%d sim=%d charge=%d", !!(was & HAL_CRASH_RADIO),
	        !!(was & HAL_CRASH_SIM), !!(was & HAL_CRASH_CHARGE));
}

static int panic_cb(FAR struct notifier_block *nb, unsigned long action, FAR void *data) {
	(void)nb;
	(void)data;
	if (action != PANIC_KERNEL)
		return 0;
	int was = fw89_crash_stop();
	if (was >= 0) {
		char text[48];
		fw89_crash_stop_text(text, sizeof(text), was);
		syslog(LOG_EMERG, "%s\n", text);
	}
	return 0;
}

static struct notifier_block g_panic_nb = {.notifier_call = panic_cb, .priority = INT_MAX};

void fw89_crash_stop_initialize(void) {
	panic_notifier_chain_register(&g_panic_nb);
}
