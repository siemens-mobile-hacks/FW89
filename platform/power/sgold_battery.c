/* SPDX-License-Identifier: MIT */
/* S66 EELITE version 0. See doc/hw/sgold-s66-power.md. */
#include <errno.h>
#include <board.h>
#include <hal/sgold_adc.h>
#include <platform/power.h>

#include "eelite.h"

static struct eelite_block calibration;

static int word(unsigned int offset) {
	const uint8_t *p = calibration.data + offset;
	return p[0] | (p[1] << 8);
}

int power_init(void) {
	if (!fw89_board_is(FW89_PHONE_S66))
		return -ENODEV;
	const uint8_t *ee = (const uint8_t *)(FW89_FLASH_BASE + 0xfe0000u);
	int ret = eelite_find(ee, 0x20000, 67, &calibration);
	if (ret < 0)
		return ret;
	if (calibration.version != 0 || calibration.size != 20 || word(0) == 0 ||
	        word(0) >= word(4) || word(4) > 4095 || word(2) < 3500 || word(2) > 5000 ||
	        word(6) == 0 || word(6) >= word(2))
		return -EINVAL;
	return 0;
}

int power_battery_read(struct power_battery *bat) {
	uint16_t raw;
	int ret = hal_s66_battery_adc(&raw);
	if (ret < 0)
		return ret;
	int mv = word(2) + ((int)raw - word(4)) * word(6) / (word(4) - word(0));
	if (mv < 2000 || mv > 5000)
		return -ERANGE;
	*bat = (struct power_battery){.normal = raw, .mv = mv, .calibrated = true};
	return 0;
}
