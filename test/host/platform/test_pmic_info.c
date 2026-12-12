/* SPDX-License-Identifier: MIT */
/*
 * platform/pmic's identification check and turn-off reason decode (doc/hw/pmic.md facts 2, 16,
 * 20) on stubbed hal/pmic answers: the emulator's 0x85 and 0x20, the owner's S75's 0x25 and 0x4a.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/pmic.h>
#include <platform/power.h>

#include "../lib/check.h"

static uint8_t pmic_id_value;
static int turnoff_ret;
static char logs[4][200];
static unsigned int log_count;

int hal_pmic_init(void) {
	return 0;
}

uint8_t hal_pmic_id(void) {
	return pmic_id_value;
}

int hal_pmic_turnoff_reason(uint8_t *reason) {
	*reason = 0x4A;
	return turnoff_ret;
}

int hal_pmic_irq_status(uint8_t status[2]) {
	status[0] = status[1] = 0;
	return 0;
}

int hal_pmic_power_off(void) {
	return 0;
}

int hal_pmic_supply_control_init(uint8_t *before) {
	*before = 0x7F;
	return 0;
}

int hal_pmic_stock_boot_rest(uint8_t before[3]) {
	before[0] = before[1] = before[2] = 0;
	return 0;
}

bool power_charger_known(void) {
	return true;
}

enum power_charger power_charger(void) {
	return POWER_CHARGER_NONE;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	(void)level;
	va_start(ap, fmt);
	if (log_count < sizeof(logs) / sizeof(logs[0]))
		vsnprintf(logs[log_count++], sizeof(logs[0]), fmt, ap);
	va_end(ap);
}

static void test_decode(void) {
	static const struct {
		uint8_t raw;
		enum pmic_turnoff code;
	} cases[] = {
	        {0x00, PMIC_TURNOFF_NO_REASON},
	        {0x01, PMIC_TURNOFF_OVERVOLTAGE_VBATT},
	        {0x02, PMIC_TURNOFF_WATCHDOG_MAX},
	        {0x04, PMIC_TURNOFF_WATCHDOG_MIN},
	        {0x08, PMIC_TURNOFF_BY_REGISTER},
	        {0x10, PMIC_TURNOFF_UNDERVOLTAGE_REG1},
	        {0x20, PMIC_TURNOFF_UNDERVOLTAGE_REG2A}, /* the emulator */
	        {0x40, PMIC_TURNOFF_UNDERVOLTAGE_REG3},
	        {0x4A, PMIC_TURNOFF_BY_REGISTER}, /* the owner's S75, 2026-12-06 */
	        {0x42, PMIC_TURNOFF_UNDERVOLTAGE_VBATT},
	        {0x80, PMIC_TURNOFF_UNDERVOLTAGE_VBATT},
	        {0xFF, PMIC_TURNOFF_BY_REGISTER},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		CHECK_INT(pmic_turnoff_decode(cases[i].raw), cases[i].code);
	CHECK_STR(pmic_turnoff_name(pmic_turnoff_decode(0x4A)), "by-register");
	CHECK_STR(pmic_turnoff_name(pmic_turnoff_decode(0x20)), "undervoltage-reg2a");
}

static void test_init(void) {
	pmic_id_value = 0x25;
	turnoff_ret = 0;
	CHECK_INT(pmic_init(), 0);
	CHECK(pmic_boot_info()->known);
	CHECK(pmic_boot_info()->turnoff_read);
	CHECK_INT(pmic_boot_info()->turnoff, 0x4A);
	CHECK_INT(log_count, 2);
	CHECK_STR(logs[0], "pmic: id 0x25 (ST model 5 revision 4), last turn-off 0x4a by-register");
	CHECK_STR(logs[1], "pmic: SUPPLY_CONTROL_1 0x7f, now 0xff as the stock");
}

static void test_known(void) {
	bool dialog;
	unsigned int model, revision;

	pmic_id_decode(0x25, &model, &revision, &dialog);
	CHECK_INT(model, 5);
	CHECK_INT(revision, 4);
	CHECK(!dialog);
	pmic_id_decode(0x85, &model, &revision, &dialog);
	CHECK(dialog);
}

int main(void) {
	test_decode();
	test_known();
	test_init();
	return check_result("pmic_info");
}
