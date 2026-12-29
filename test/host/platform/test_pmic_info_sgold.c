/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phones' first PMIC status read (doc/hw/sgold-s66-charging.md fact 2) on a PMIC whose
 * status bytes are cleared by a read: an owner's SL65 started with 0x04, overtemperature.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/sgold.h>
#include <platform/pmic.h>
#include <platform/power.h>

#include "../lib/check.h"

static uint8_t start_id, latched[2];
static bool bus_fails;
static char order[8]; /* i: identification, m: masks, s: status */
static char logs[512];

static void step(char c) {
	size_t n = strlen(order);

	CHECK(n + 1 < sizeof(order));
	if (n + 1 < sizeof(order))
		order[n] = c;
}

bool hal_sgold_pmic_start(uint8_t *id, uint8_t *turnoff, bool *turnoff_read) {
	step('i');
	*id = start_id;
	*turnoff = 0x08;
	*turnoff_read = true;
	return start_id == 0xFC;
}

bool hal_sgold_pmic_read(uint8_t reg, uint8_t *value) {
	(void)reg;
	*value = 0;
	return true;
}

int hal_pmic_irq_masks_init(void) {
	step('m');
	return bus_fails ? -EIO : 0;
}

int hal_pmic_irq_status(uint8_t status[2]) {
	step('s');
	memcpy(status, latched, 2);
	memset(latched, 0, 2);
	return 0;
}

bool power_charger_known(void) {
	return false;
}

enum power_charger power_charger(void) {
	return POWER_CHARGER_NONE;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	size_t n = strlen(logs);
	va_list ap;

	(void)level;
	va_start(ap, fmt);
	vsnprintf(logs + n, sizeof(logs) - n, fmt, ap);
	va_end(ap);
}

static void start(uint8_t id, uint8_t s1) {
	start_id = id;
	latched[0] = s1;
	latched[1] = 0;
	memset(order, 0, sizeof(order));
	memset(logs, 0, sizeof(logs));
	CHECK_INT(pmic_init(), 0);
}

int main(void) {
	enum power_charger state = POWER_CHARGER_NONE;
	uint8_t status[2];

	/* an unknown part: neither written nor read */
	start(0x00, 0x04);
	CHECK_STR(order, "i");
	CHECK_INT(pmic_boot_info()->irq[0], 0xFF);

	bus_fails = true;
	start(0xFC, 0x04);
	CHECK_STR(order, "im");
	CHECK_INT(pmic_boot_info()->irq[0], 0xFF);
	CHECK(strstr(logs, "not read") != NULL);
	bus_fails = false;

	/* overtemperature from before the start: recorded, and gone when the charger looks */
	start(0xFC, 0x04);
	CHECK_STR(order, "ims");
	CHECK_INT(pmic_boot_info()->irq[0], 0x04);
	CHECK(strstr(logs, "status at start 0x04 0x00") != NULL);
	CHECK_INT(hal_pmic_irq_status(status), 0);
	CHECK_INT(power_charger_eval(&state, status[0], status[1]), 0);

	start(0xFC, 0);
	CHECK(strstr(logs, "status at start") == NULL);
	return check_result("pmic_info_sgold");
}
