/* SPDX-License-Identifier: MIT */
/*
 * platform/pmic's identification check and turn-off reason decode (doc/hw/pmic.md facts 2, 16,
 * 20) on stubbed hal/pmic answers: the emulator's 0x85 and 0x20, the owner's S75's 0x25 and 0x4a.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/wait.h>
#include <unistd.h>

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
static unsigned int usb_boots;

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

int hal_pmic_crash_beep(bool panic) {
	(void)panic;
	return 0;
}

int hal_pmic_power_off(void) {
	return 0;
}

const struct fw89_board_pmic_stock *hal_pmic_stock(void) {
	return hal_pmic_stock_for(hal_pmic_type_of(pmic_id_value));
}

int hal_pmic_start_values(uint8_t *before) {
	before[0] = 0x2F;
	return 0;
}

int hal_pmic_usb_boot(void) {
	usb_boots++;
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

#if FW89_IMAGE_HAS_S75
#define S75_S68_START \
	"pmic: start values 09:2f>ff 0b:00>12 08:00>00 0c:00>07 0d:00>00 12:00>00 13:00>00 14:00>3a"
#else
#define S75_S68_START \
	"pmic: start values 09:2f>ff 0b:00>12 06:00>0d 07:00>09 08:00>00 0c:00>07 0d:00>00 12:00>00 " \
	"13:00>00 14:00>3a"
#endif

static void test_init(void) {
	pmic_id_value = 0x25;
	turnoff_ret = 0;
	CHECK_INT(pmic_init(), 0);
	CHECK_INT(pmic_init(), 0);
	CHECK_INT(usb_boots, 1);
	CHECK(pmic_boot_info()->known);
	CHECK_INT(pmic_boot_info()->type, 3);
	CHECK(pmic_boot_info()->turnoff_read);
	CHECK_INT(pmic_boot_info()->turnoff, 0x4A);
	CHECK_STR(logs[0],
	        "pmic: id 0x25 (ST model 5 revision 4, type 3), last turn-off 0x4a by-register");
#if FW89_IMAGE_HAS_EL71
	/* doc/hw/pmic.md facts 25, 36 */
	CHECK_STR(logs[1], "pmic: start values 06:2f>0d 0b:00>12 0c:00>07 14:00>3a");
#else
	CHECK_STR(logs[1], S75_S68_START);
#endif
}

/* Fact 35: the stock runs on with an identification it doesn't know; so does FW89. */
static void test_unknown(void) {
	pmic_id_value = 0x00;
	log_count = 0;
	CHECK_INT(pmic_init(), 0);
	CHECK(!pmic_boot_info()->known);
	CHECK_INT(pmic_boot_info()->type, 0x0F);
	CHECK_STR(logs[0], "pmic: id 0x00 (ST model 0 revision 0, type 15 unknown, as the stock), "
	                   "last turn-off 0x4a by-register");
#if FW89_IMAGE_HAS_EL71
	CHECK_INT(log_count, 1);
#else
	CHECK_STR(logs[1], S75_S68_START);
#endif
}

/* Facts 16, 25: the EL71's types 0 and 1 have their own start values. */
static void test_el71_type_0(void) {
	pmic_id_value = 0x84;
	log_count = 0;
	CHECK_INT(pmic_init(), 0);
	CHECK_INT(pmic_boot_info()->type, 0);
#if FW89_IMAGE_HAS_EL71
	CHECK_STR(logs[1], "pmic: start values 07:2f>01 06:00>0d 08:00>00 09:00>b7 14:00>01");
#else
	CHECK_STR(logs[1], S75_S68_START);
#endif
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

/* pmic_init() runs once per process. */
static void in_child(void (*test)(void)) {
	pid_t pid = fork();

	if (pid == 0) {
		test();
		_exit(check_result("pmic_info child"));
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(void) {
	test_decode();
	test_known();
	in_child(test_init);
	in_child(test_unknown);
	in_child(test_el71_type_0);
	return check_result("pmic_info");
}
