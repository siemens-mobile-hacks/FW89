/* SPDX-License-Identifier: MIT */
/*
 * The stock EEPROM's readers at run time that share EEFULL's read-while-write partition with the
 * data region (platform/power/eeprom_region.h): layer 1's calibration, the transceiver's choice and
 * the battery's empty voltages read only with the flash held, and give it back.
 */
#include <errno.h>
#include <stdbool.h>

#include <board.h>
#include <hal/rf.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <siegsm/port/l1hw.h>

#include "check.h"
#include "eelite.h"
#include "rf_detect.h"

static unsigned reads;
static bool held, refuse, missing;

bool flashmap_apps_hold(bool on) {
	CHECK(held != on);
	held = on && !refuse;
	return !refuse;
}

int eefull_read(const uint8_t *region, uint32_t size, uint32_t id, uint8_t *buf, uint32_t max,
        uint32_t *len, uint8_t *version) {
	(void)region;
	(void)size;
	(void)id;
	CHECK(held != refuse);
	reads++;
	if (missing)
		return -ENOENT;
	memset(buf, 0, max);
	*len = max;
	*version = 1;
	return 0;
}

void rf_detect(const uint8_t *lite, uint32_t lite_size, const uint8_t *full, uint32_t full_size,
        struct rf_detect *out) {
	CHECK(lite && lite_size && full && full_size);
	CHECK(held);
	reads++;
	*out = (struct rf_detect){.chip = HAL_RF_HD155153NP};
}

const char *rf_detect_why_name(enum rf_detect_why why) {
	(void)why;
	return "";
}

void hal_rf_select(enum hal_rf_chip chip, unsigned int subrange) {
	(void)subrange;
	CHECK_INT(chip, HAL_RF_HD155153NP);
}

int hal_rf_board_init(void) {
	CHECK(!held);
	return 0;
}

void cpu_sleep_radio(bool on) {
	(void)on;
}

void power_battery_cutoffs_parse(const uint8_t *buf, uint32_t len, struct power_battery_cutoffs *c) {
	(void)buf;
	(void)len;
	c->idle = 3300;
}

int main(void) {
	uint8_t buf[8], version;
	uint32_t len;

	CHECK_INT(l1hw_cal_eefull(5439, buf, sizeof(buf), &len, &version), 0);
	CHECK(reads == 1 && !held);
	missing = true;
	CHECK_INT(l1hw_cal_eefull(5439, buf, sizeof(buf), &len, &version), -ENOENT);
	refuse = true; /* it may be there */
	CHECK_INT(l1hw_cal_eefull(5439, buf, sizeof(buf), &len, &version), -EAGAIN);
	missing = refuse = false;
	CHECK(reads == 3 && !held);

	CHECK_INT(l1hw_rf_board_init(), 0);
	CHECK(reads == 4 && !held);
	CHECK_INT(power_battery_stock_cutoffs().idle, 3300);
	CHECK(reads == 5 && !held);
	return check_result("test_eeprom_hold");
}
