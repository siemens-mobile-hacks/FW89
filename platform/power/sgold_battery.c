/* SPDX-License-Identifier: MIT */
/* S66 EELITE version 0. See doc/hw/sgold-s66-power.md. */
#include <errno.h>
#include <board.h>
#include <hal/sgold_adc.h>
#include <platform/power.h>
#include <platform/sgold_resources.h>

#include "eelite.h"

/* The EELITE bank also contains writable S66 sectors. Retain only the
 * validated values, never the eelite_find pointer into NOR. */
static struct {
	uint16_t low, mv, high, span;
} cal;

static int word(const uint8_t *p) {
	return p[0] | (p[1] << 8);
}

int power_init(void) {
	/* The S65's stock keeps the same EELITE bank at FE0000 (tools/sgold/full.py's stock map). */
	if (!fw89_board_is(FW89_PHONE_S66) && !fw89_board_is(FW89_PHONE_S65))
		return -ENODEV;
	if (cal.span)
		return 0;
	const uint8_t *ee = (const uint8_t *)(FW89_FLASH_BASE + 0xfe0000u);
	struct eelite_block calibration;
	int ret = eelite_find(ee, 0x20000, 67, &calibration);
	if (ret < 0)
		return ret;
	if (calibration.version != 0 || calibration.size != 20)
		return -EINVAL;
	const uint8_t *p = calibration.data;
	int low = word(p), mv = word(p + 2), high = word(p + 4), span = word(p + 6);
	if (!low || low >= high || high > 4095 || mv < 3500 || mv > 5000 || !span || span >= mv)
		return -EINVAL;
	cal.low = low;
	cal.mv = mv;
	cal.high = high;
	cal.span = span;
	return 0;
}

bool sgold_calibration_load(void) {
	return power_init() == 0;
}

bool sgold_calibration_ready(void) {
	return cal.span != 0;
}

int power_battery_read(struct power_battery *bat) {
	if (!cal.span)
		return -ENODEV;
	uint16_t raw;
	int ret = hal_s66_battery_adc(&raw);
	if (ret < 0)
		return ret;
	int mv = cal.mv + ((int)raw - cal.high) * cal.span / (cal.high - cal.low);
	if (mv < 2000 || mv > 5000)
		return -ERANGE;
	*bat = (struct power_battery){.normal = raw, .mv = mv, .calibrated = true};
	return 0;
}
