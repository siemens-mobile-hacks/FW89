/* SPDX-License-Identifier: MIT */
/* hal/crash.h: the transmitter first. */
#include <hal/charge_tick.h>
#include <hal/crash.h>
#include <hal/light.h>
#include <hal/sim.h>
#include <hal/tpu.h>

unsigned int hal_crash_stop(void) {
	unsigned int was = 0;

	if (hal_tpu_crash_stop())
		was |= HAL_CRASH_RADIO;
	if (hal_sim_crash_off())
		was |= HAL_CRASH_SIM;
	if (hal_charge_crash_stop())
		was |= HAL_CRASH_CHARGE;
	hal_light_crash_off();
	return was;
}
