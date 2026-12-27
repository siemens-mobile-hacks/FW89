/* SPDX-License-Identifier: MIT */
/* The SGOLD2 phones' switch-off and restart (platform/power/sgold2_off.c): what they do, in order, and
 * that a hang in any step leaves the PMIC's watchdog to end it (doc/hw/pmic.md "Switching off"). */
#include <errno.h>

#include <hal/pmic.h>
#include <hal/tpu.h>
#include <platform/dsp.h>
#include <platform/pmic.h>

#include "off_steps.h"

static int pmic_result, boost_result;
static bool torch, guarded;

int dsp_pcm_shutdown(void) {
	step("pcm");
	return 0;
}

int dsp_power_down(void) {
	step("dsp");
	return 0;
}

int dsp_park(void) {
	return 0;
}

int hal_pmic_switch_off_supplies(void) {
	step("supplies");
	return 0;
}

bool display_torch_available(void) {
	return torch;
}

bool hal_tpu_crash_stop(void) {
	step("tpu");
	return true;
}

int display_backlight_prepare_reset(void) {
	step("boost");
	return boost_result;
}

void hal_pmic_charge_uc_low(void) {
	step("gate");
}

int pmic_power_off(void) {
	step("pmic");
	return pmic_result;
}

void hal_pmic_wdt_force_off(bool guard) {
	guarded = guard;
	step("force");
	longjmp(ended, 1);
}

#define OFF "flash drain serve unserved charge pcm dsp supplies dark display gate alarm mark pmic tpu force "

static bool restarted;
uint32_t hal_reset_status(void) {
	return 0x12;
}

bool hal_was_restarted(void) {
	return restarted;
}

int main(void) {
	uint32_t status;

	CHECK(!power_was_reset(&status) && status == 0x12);
	restarted = true;
	CHECK(power_was_reset(&status));
	CHECK_STR(run(power_off), OFF);
	CHECK(guarded);
	pmic_result = -EIO;
	CHECK_STR(run(power_off), OFF);
	CHECK(!guarded);
	torch = true;
	CHECK_STR(run(power_off), "flash drain serve unserved charge pcm dsp supplies boost display gate alarm mark pmic tpu force ");

	const char *const restart = "flash sim drain serve unserved charge pcm boost drain tpu mark reset ";
	CHECK_STR(run(power_restart), restart);
	check_hangs(power_restart);
	check_hangs(power_off);
	torch = false;
	check_hangs(power_off);

	sim_result = -ETIMEDOUT;
	CHECK_STR(run(power_restart), "flash sim " OFF);
	sim_result = 0;
	boost_result = -EIO;
	CHECK_STR(run(power_restart), "flash sim drain serve unserved charge pcm boost " OFF);
	return check_result("test_sgold2_off");
}
