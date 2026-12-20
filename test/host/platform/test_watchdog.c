/* SPDX-License-Identifier: MIT */
/* Exercise heartbeat races and long registration timeouts with a deterministic clock. */
#include <stdio.h>
#include <string.h>

#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/watchdog.h>

static uint64_t now;
static int beat = -1, stops, renewals, serves;

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

uint64_t hal_time_us(void) {
	uint64_t sample = now;
	if (beat >= 0) {
		int id = beat;
		beat = -1;
		now++;
		watchdog_beat(id);
	}
	return sample;
}

bool hal_pmic_wdt_lease(uint32_t us) {
	renewals++;
	return us == WATCHDOG_LEASE_MS * 1000u;
}

void hal_pmic_wdt_stop(void) {
	stops++;
}

bool hal_pmic_wdt_serve(void) {
	serves++;
	return true;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level;
	(void)fmt;
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	if (strcmp(argv[1], "idle") == 0) {
		/* An idle client isn't checked; its next beat ends that, and the gap isn't counted. */
		int id = watchdog_register("waiter", 1000u);
		const char *name;
		uint32_t timeout, longest;
		watchdog_idle(id);
		now = 60000000u;
		if (!watchdog_check() || stops != 0)
			return 1;
		if (!watchdog_client(id, &name, &timeout, &longest) || longest != 0)
			return 1;
		watchdog_beat(id);
		now += 1001000u;
		return watchdog_check() || stops != 1;
	}
	bool race = strcmp(argv[1], "race") == 0;
	uint32_t ms = race ? 1000u : 4294968u;
	int id = watchdog_register("tester", ms);
	if (id < 0)
		return 1;
	now = WATCHDOG_CHECK_MS * 1000u;
	/* A client beats between the timer sample and the locked snapshot. */
	if (race)
		beat = id;
	if (!watchdog_check() || renewals != 1 || stops != 0) {
		fprintf(stderr, "healthy client rejected (%s)\n", argv[1]);
		return 1;
	}
	if (strcmp(argv[1], "shutdown") == 0) {
		watchdog_shutdown();
		return watchdog_check() || stops != 1 || renewals != 1;
	}
	now = (race ? now : 0) + (uint64_t)ms * 1000;
	if (!watchdog_check() || renewals != 2 || serves != 2 || stops != 0)
		return 1;
	now++;
	if (watchdog_check() || watchdog_check() || renewals != 2 || stops != 1)
		return 1;
	return 0;
}
