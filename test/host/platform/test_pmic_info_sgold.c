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
#include <sys/wait.h>
#include <unistd.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/sgold.h>
#include <platform/pmic.h>
#include <platform/power.h>

#include "../lib/check.h"

static uint8_t start_id, latched[2];
static bool bus_fails;
static char order[64]; /* the accesses: i first contact, r read, w write, each with its register */
static char logs[512];

static void step(const char *fmt, unsigned a, unsigned b) {
	size_t n = strlen(order);

	snprintf(order + n, sizeof(order) - n, fmt, a, b);
}

bool hal_sgold_pmic_start(uint8_t *id, uint8_t *turnoff, bool *turnoff_read) {
	step("i", 0, 0);
	*id = start_id;
	*turnoff = 0x08;
	*turnoff_read = start_id != 0;
	return start_id == 0xFC;
}

bool hal_sgold_pmic_read(uint8_t reg, uint8_t *value) {
	step(" r%02x", reg, 0);
	*value = 0;
	if (reg == 1 || reg == 2) {
		*value = latched[reg - 1];
		latched[reg - 1] = 0;
	}
	return true;
}

bool hal_sgold_pmic_charger(uint8_t reg, uint8_t *value, bool read) {
	if (read)
		return hal_sgold_pmic_read(reg, value);
	step(" w%02x:%02x", reg, *value);
	return !bus_fails;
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

/* pmic_init() and the masks' write run once in a process. */
static void start(uint8_t id, uint8_t s1, bool fails, void (*check)(void)) {
	pid_t pid = fork();

	if (pid == 0) {
		start_id = id;
		latched[0] = s1;
		bus_fails = fails;
		check();
		_exit(check_result("pmic_info_sgold child"));
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void silent(void) {
	CHECK_INT(pmic_init(), -EIO);
	CHECK_STR(order, "i");
	CHECK_INT(pmic_boot_info()->turnoff, 0xFF);
}

/* neither written nor read */
static void unknown(void) {
	CHECK_INT(pmic_init(), 0);
	CHECK_STR(order, "i");
	CHECK(!pmic_boot_info()->known);
	CHECK_INT(pmic_boot_info()->irq[0], 0xFF);
	CHECK(strstr(logs, "not read") == NULL);
}

static void failing(void) {
	CHECK_INT(pmic_init(), 0);
	CHECK_STR(order, "i w03:0a");
	CHECK_INT(pmic_boot_info()->irq[0], 0xFF);
	CHECK(strstr(logs, "status not read") != NULL);
}

/* overtemperature from before the start: recorded, and gone when the charger looks */
static void overtemperature(void) {
	enum power_charger state = POWER_CHARGER_NONE;
	uint8_t status[2];

	CHECK_INT(pmic_init(), 0);
	CHECK_STR(order, "i w03:0a w04:40 r01 r02");
	CHECK(pmic_boot_info()->known);
	CHECK_INT(pmic_boot_info()->type, 0);
	CHECK_INT(pmic_boot_info()->irq[0], 0x04);
	CHECK(strstr(logs, "status at start 0x04 0x00") != NULL);
	/* the charger: no second write of the masks */
	CHECK_INT(hal_pmic_irq_masks_init(), 0);
	CHECK_INT(hal_pmic_irq_status(status), 0);
	CHECK_STR(order, "i w03:0a w04:40 r01 r02 r01 r02");
	CHECK_INT(power_charger_eval(&state, status[0], status[1]), 0);
}

static void quiet(void) {
	CHECK_INT(pmic_init(), 0);
	CHECK(strstr(logs, "status at start") == NULL);
}

int main(void) {
	start(0x00, 0x04, false, silent);
	start(0x25, 0x04, false, unknown);
	start(0xFC, 0x04, true, failing);
	start(0xFC, 0x04, false, overtemperature);
	start(0xFC, 0, false, quiet);
	return check_result("pmic_info_sgold");
}
