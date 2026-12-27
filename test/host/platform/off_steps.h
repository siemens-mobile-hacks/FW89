/* SPDX-License-Identifier: MIT */
/* What a switch-off and a restart call, for test_sgold_power.c and test_sgold2_off.c: each step is
 * noted, and one can be made to hang. */
#pragma once

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>
#include <siegsm/sim.h>

#include "../lib/check.h"

static char steps[256];
static int sim_result;
static jmp_buf ended;

static const char *stuck; /* the step that never returns */

static void step(const char *name) {
	strncat(steps, name, sizeof(steps) - strlen(steps) - 1);
	strncat(steps, " ", sizeof(steps) - strlen(steps) - 1);
	if (stuck && !strcmp(name, stuck))
		longjmp(ended, 1);
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_log(enum hal_log_level level, const char *format, ...) {
	(void)level;
	(void)format;
}

void hal_msleep(uint32_t ms) {
	(void)ms;
	longjmp(ended, 1);
}

void power_charge_end(void) {
	step("charge");
}

int flashmap_freeze(uint32_t timeout_ms) {
	(void)timeout_ms;
	step("flash");
	return 0;
}

int sim_prepare_reset(uint32_t timeout_ms) {
	(void)timeout_ms;
	step("sim");
	return sim_result;
}

int display_backlight_set(unsigned int level) {
	step(level ? "light" : "dark");
	return 0;
}

int display_off(void) {
	step("display");
	return 0;
}

int platform_console_drain(unsigned int timeout_ms) {
	(void)timeout_ms;
	step("drain");
	return 0;
}

void rtc_alarm_going_off(void) {
	step("alarm");
}

void hal_rtc_mark_set(uint32_t mark) {
	CHECK_INT(mark, HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	step("mark");
}

bool hal_pmic_wdt_serve(void) {
	step("serve");
	return true;
}

void watchdog_shutdown(void) {
	step("unserved");
}

void hal_scu_reset(void) {
	step("reset");
	longjmp(ended, 1);
}

static const char *run(void (*end)(void)) {
	steps[0] = 0;
	if (!setjmp(ended))
		end();
	return steps;
}

/* However a step after the first two hangs, the PMIC's watchdog was served once and is left alone, and
 * the mark of a switch-off as asked isn't set yet. */
static void check_hangs(void (*end)(void)) {
	char all[sizeof(steps)], *rest = all;

	strcpy(all, run(end));
	for (char *name; (name = strsep(&rest, " ")) && *name;) {
		stuck = name;
		const char *got = run(end);
		const char *serve = strstr(got, "serve "), *unserved = strstr(got, "unserved "), *mark = strstr(got, "mark ");
		if (!strcmp(name, "flash") || !strcmp(name, "sim") || !strcmp(name, "drain"))
			continue; /* each has its own limit */
		CHECK(serve);
		CHECK(!strcmp(name, "serve") || (unserved && unserved > serve));
		CHECK(!mark || !strcmp(name, "mark") || !strcmp(name, "pmic") ||
		      !strcmp(name, "force") || !strcmp(name, "reset") ||
		      (!strcmp(name, "tpu") && strstr(got, "pmic ")));
	}
	stuck = NULL;
}
