/* SPDX-License-Identifier: MIT */
/* platform/cpu on the SGOLD (doc/sleep.md, "The SGOLD phones"): what keeps the phone out of the deep sleep,
   and that a sleep that went wrong is the last one. */
#include <hal/sgold.h>
#include <platform/pmic.h>
#include <platform/rtc.h>
#include <platform/sd.h>

#include "../lib/check.h"
#include "cpu_fakes.h"

static uint32_t registers;
static bool flash, card, motor, keys;
uint32_t hal_sccu_busy(void) { return registers; }
int hal_cfi_busy(void) { return flash; }
bool sd_busy(void) { return card; }
bool hal_sgold_motor_on(void) { return motor; }
bool hal_sgold_keypad_lit(void) { return keys; }

void hal_clock_run_bus(struct hal_clock_bus *now, struct hal_clock_bus *at) {
	if (now)
		memset(now, 0, sizeof(*now));
	if (at)
		memset(at, 0, sizeof(*at));
}
void hal_msleep(uint32_t ms) { (void)ms; }

static uint32_t mark;
static struct pmic_boot boot;
uint32_t rtc_last_mark(void) { return mark; }
const struct pmic_boot *pmic_boot_info(void) { return &boot; }
enum pmic_turnoff pmic_turnoff_decode(uint8_t raw) { return (enum pmic_turnoff)raw; }

/* Sleeps in n idles. */
static unsigned int idle(unsigned int n) {
	const unsigned int before = sleeps;

	while (n--)
		cpu_idle();
	return sleeps - before;
}

static struct cpu_sleep_stats stats(void) {
	struct cpu_sleep_stats s;

	cpu_sleep_stats(&s);
	return s;
}

static void stays_awake(enum cpu_sleep_busy why) {
	const uint32_t before = stats().short_busy[why];
	const uint64_t us = stats().awake_us[why];

	CHECK_INT(idle(5), 0);
	CHECK_INT(stats().short_busy[why], before + 5);
	CHECK_INT(stats().awake_us[why], us + 50);
}

static void vetoes(void) {
	for (unsigned int i = CPU_SLEEP_BUSY_DSP; i <= CPU_SLEEP_BUSY_FAST; i++) {
		registers = 1u << i;
		stays_awake((enum cpu_sleep_busy)i);
	}
	registers = 0;
	flash = true, stays_awake(CPU_SLEEP_BUSY_FLASH), flash = false;
	card = true, stays_awake(CPU_SLEEP_BUSY_CARD), card = false;
	motor = true, stays_awake(CPU_SLEEP_BUSY_MOTOR), motor = false;
	keys = true, stays_awake(CPU_SLEEP_BUSY_KEYS), keys = false;
	cable = true;
	CHECK_INT(idle(5), 0);
	cable = false;
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, true);
	CHECK_INT(idle(5), 0);
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, false);
	cpu_sleep_radio(true);
	const uint64_t radio = stats().awake_us[CPU_AWAKE_RADIO];
	CHECK_INT(idle(5), 0);
	CHECK_INT(stats().awake_us[CPU_AWAKE_RADIO], radio + 50);
	cpu_sleep_radio(false);
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	const uint64_t client = stats().awake_us[CPU_AWAKE_CLIENT];
	CHECK_INT(idle(5), 0);
	CHECK_INT(stats().awake_us[CPU_AWAKE_CLIENT], client + 50);
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_26M);
	CHECK(idle(5) > 0);
}

/* The checks of a switch to 208 MHz are logged when there was one: with the screen dark there is none. */
static void checked(void) {
	static const char *const line = "208 MHz checked, at switch";

	cpu_max_set(CPU_LEVEL_104M);
	cpu_screen_dark(true);
	logged[0] = 0;
	CHECK_INT(cpu_max_set(CPU_LEVEL_208M), 0);
	CHECK(!strstr(logged, line));
	cpu_screen_dark(false);
	cpu_max_set(CPU_LEVEL_104M);
	logged[0] = 0;
	CHECK_INT(cpu_max_set(CPU_LEVEL_208M), 0);
	CHECK(strstr(logged, line) != NULL);
}

int main(int argc, char **argv) {
	const char *way = argc > 1 ? argv[1] : "";
	const uint32_t asleep = HAL_RTC_MARK(HAL_RTC_MARK_ASLEEP_OFF, 50, 7);

	/* The oscillator, and with it the STM, off for 200 ms, the CPU awake for 6 ms of them. */
	next = (struct hal_sccu_sleep){.end = HAL_SCCU_FULL, .stm_us = 6000, .real_us = 206000};
	cpu_sleep_temperature(2980);
	if (!strcmp(way, "ok")) {
		mark = asleep; /* the battery came out in a sleep: no fault */
		CHECK(idle(20) > 5);
		CHECK_INT(stats().worst_awake_us, 6000);
		vetoes();
		next.stm_us = next.real_us; /* an STM that goes on, as the emulator's may */
		CHECK(idle(20) > 5);
		CHECK_INT(stats().stop, CPU_SLEEP_GOES_ON);
		CHECK_INT(stats().late, 0);
	} else if (!strcmp(way, "checked")) {
		checked();
	} else if (!strcmp(way, "abandoned")) {
		next.end = HAL_SCCU_ABANDONED;
		CHECK(idle(20) > 5);
		CHECK_INT(stats().abandoned, sleeps);
		CHECK_INT(stats().stop, CPU_SLEEP_GOES_ON);
	} else if (!strcmp(way, "slow")) {
		CHECK(idle(20) > 5);
		next.stm_us = 60000;
		CHECK_INT(idle(20), 1);
		CHECK_INT(stats().stop, CPU_SLEEP_STOP_LATE);
		CHECK_INT(stats().late, 1);
	} else if (!strcmp(way, "long")) {
		next.frames = 2; /* above what was asked for */
		CHECK_INT(idle(20), 1);
		CHECK_INT(stats().stop, CPU_SLEEP_STOP_LATE);
	} else if (!strcmp(way, "hung")) {
		mark = asleep;
		boot = (struct pmic_boot){.turnoff = PMIC_TURNOFF_WATCHDOG_MAX, .turnoff_read = true};
		CHECK_INT(idle(20), 0);
		CHECK_INT(stats().stop, CPU_SLEEP_STOP_HUNG);
	} else if (!strcmp(way, "step")) {
		mark = asleep | HAL_SCCU_STEP_PLL_LOCK << HAL_RTC_MARK_STEP_SHIFT;
		CHECK_INT(idle(20), 0);
		CHECK_INT(stats().stop, CPU_SLEEP_STOP_HUNG);
	} else if (!strcmp(way, "itcm")) {
		no_routine = true;
		CHECK_INT(idle(20), 0);
		CHECK_INT(stats().stop, CPU_SLEEP_STOP_ROUTINE);
	} else {
		CHECK(!"a way");
	}
	return check_result("test_cpu_sgold");
}
