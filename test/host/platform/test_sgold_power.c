/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' restart and switch-off (platform/power/sgold_power.c): what they do, in order,
 * and that a SIM which doesn't shut down ends in a switch-off (doc/hw/sgold-s66-power.md). */
#include <errno.h>

#include <hal/clock.h>
#include <hal/pmic.h>
#include <hal/sgold.h>
#include <hal/tpu.h>

#include "off_steps.h"

static uint32_t reset_status;
static bool pmic_result;

bool hal_sgold_power_off(void) {
	step("pmic");
	return pmic_result;
}

static bool publishing;
void hal_tpu_irq_enable(bool enable) {
	publishing = enable;
}

void hal_tpu_mid_irq_enable(bool enable) {
	publishing = publishing || enable;
}

bool hal_tpu_crash_stop(void) {
	step("tpu");
	return true;
}

bool hal_clock_run(enum hal_clock_level level) {
	step(level == HAL_CLOCK_104M ? "104" : "clock");
	return true;
}

int hal_pmic_crash_beep(bool panic) {
	(void)panic;
	return 0;
}

uint32_t hal_reset_status(void) {
	return reset_status;
}

int main(void) {
	const char *const off = "flash drain serve unserved charge dark display alarm tpu mark pmic ";
	uint32_t status;

	sim_result = 1;
	CHECK_STR(run(power_restart), "flash sim drain serve unserved charge dark display drain tpu 104 mark reset ");
	sim_result = 0;
	CHECK_STR(run(power_restart), "flash sim drain serve unserved charge dark display drain tpu 104 mark reset ");

	pmic_result = true;
	publishing = true;
	CHECK_STR(run(power_off), off);
	CHECK(!publishing);
	pmic_result = false;
	CHECK_STR(run(power_off), off);
	sim_result = -ETIMEDOUT;
	CHECK_STR(run(power_restart), "flash sim flash drain serve unserved charge dark display alarm tpu mark pmic ");

	sim_result = 0;
	check_hangs(power_off);
	check_hangs(power_restart);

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
