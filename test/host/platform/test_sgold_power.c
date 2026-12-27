/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' restart and switch-off (platform/power/sgold_power.c): what they do, in order,
 * and that a SIM which doesn't shut down ends in a switch-off (doc/hw/sgold-s66-power.md). */
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sgold.h>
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
static bool pmic_result;
static uint32_t reset_status;
static jmp_buf ended;

static const char *stuck; /* the step that never returns */

static void step(const char *name) {
	strncat(steps, name, sizeof(steps) - strlen(steps) - 1);
	strncat(steps, " ", sizeof(steps) - strlen(steps) - 1);
	if (stuck && !strcmp(name, stuck))
		longjmp(ended, 1);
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

bool hal_sgold_power_off(void) {
	step("pmic");
	return pmic_result;
}

bool hal_pmic_wdt_serve(void) {
	step("serve");
	return true;
}

void watchdog_shutdown(void) {
	step("unserved");
}

uint32_t hal_reset_status(void) {
	return reset_status;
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

int main(void) {
	const char *const off = "charge flash alarm mark serve unserved dark display pmic ";
	uint32_t status;

	sim_result = 1;
	CHECK_STR(run(power_restart), "charge flash sim serve unserved dark display drain mark reset ");
	sim_result = 0;
	CHECK_STR(run(power_restart), "charge flash sim serve unserved dark display drain mark reset ");

	pmic_result = true;
	CHECK_STR(run(power_off), off);
	pmic_result = false;
	CHECK_STR(run(power_off), off);
	sim_result = -ETIMEDOUT;
	CHECK_STR(run(power_restart), "charge flash sim charge flash alarm mark serve unserved dark display pmic ");

	/* Whatever hangs in the last steps, the PMIC's watchdog already runs out. */
	sim_result = 0;
	stuck = "dark";
	CHECK_STR(run(power_off), "charge flash alarm mark serve unserved dark ");
	CHECK_STR(run(power_restart), "charge flash sim serve unserved dark ");
	stuck = "pmic";
	CHECK_STR(run(power_off), off);

	reset_status = 0x10000003;
	CHECK(power_was_reset(&status));
	CHECK_INT(status, 0x10000003);
	reset_status = 0x20000003;
	CHECK(power_was_reset(&status));
	reset_status = 0x80000003;
	CHECK(!power_was_reset(&status));
	reset_status = 0x08000003;
	CHECK(!power_was_reset(&status));
	return check_result("test_sgold_power");
}
