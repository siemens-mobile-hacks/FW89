/* SPDX-License-Identifier: MIT */
/* platform/cpu with a serial cable on the connector, which allows no deep sleep: the PLL's lock is
   watched from the first idle on (doc/hw/clocks.md fact 51), once. */
#include "../lib/check.h"
#include "cpu_fakes.h"

int main(void) {
	cable = true;
	cpu_sleep_temperature(2980); /* powerd runs, GSM off: a sleep would be allowed */
	cpu_idle();
	CHECK_INT(watches, 1);
	for (int i = 0; i < 20; i++)
		cpu_idle();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	CHECK_INT(inits, 0);
	CHECK_INT(sleeps, 0);

	cable = false;
	for (int i = 0; i < 20; i++)
		cpu_idle();
	CHECK_INT(inits, 1);
	CHECK(sleeps > 0);
	CHECK_INT(watches, 1);
	return check_result("test_cpu_start");
}
