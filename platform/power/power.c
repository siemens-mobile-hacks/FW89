/* SPDX-License-Identifier: MIT */
/* Battery reading and switching off on the phone (platform/power.h). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/pmic.h>
#include <platform/power.h>

#include "eelite.h"

#define CALIBRATION_BLOCK 67u

static struct power_calibration cal;
static bool initialized;

static void load_calibration(void) {
	for (size_t i = 0; i < FW89_FLASH_REGION_COUNT; i++) {
		const struct fw89_board_region *r = &fw89_board_regions[i];
		struct eelite_block b;

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		int ret = eelite_find((const uint8_t *)(uintptr_t)r->start, r->size, CALIBRATION_BLOCK, &b);
		if (ret == 0)
			power_calibration_parse(b.data, b.size, b.version, &cal);
		if (cal.found)
			hal_log(HAL_LOG_INFO, "power: battery calibration v%u gain %u offset %u", cal.version,
			        cal.gain, cal.offset);
		else
			hal_log(HAL_LOG_WARN, "power: no battery calibration (%d), nominal gain", ret);
		return;
	}
	hal_log(HAL_LOG_WARN, "power: no EELITE region, nominal gain");
}

int power_init(void) {
	if (initialized)
		return 0;

	int ret = hal_adc_init();
	if (ret < 0)
		return ret;
	load_calibration();
	initialized = true;
	return 0;
}

void power_calibration_get(struct power_calibration *out) {
	*out = cal;
}

int power_battery_read(struct power_battery *bat) {
	if (!initialized)
		return -EINVAL;

	int ret = hal_adc_measure(FW89_BOARD_ADC_BATTERY, &bat->normal, &bat->inverted);
	if (ret < 0)
		return ret;
	bat->calibrated = cal.found;
	bat->mv = power_battery_mv(bat->normal, bat->inverted, &cal);
	bat->mv_nominal = power_battery_mv_nominal(bat->normal, bat->inverted);
	return 0;
}

void power_off(void) {
	hal_log(HAL_LOG_INFO, "power: off");
	if (dsp_pcm_running())
		dsp_pcm_stop();
	dsp_power_down();
	display_backlight_set(0);
	display_sleep(true);

	/*
	 * The stock order: the PMIC's switch-off request, then, as the stock firmware does when the
	 * request fails and as the EL71 does at every switch-off in the emulator, PM_WADOG toggled
	 * faster than the window allows (doc/hw/pmic.md facts 9-11). Whichever the PMIC honours
	 * first switches the phone off; the next start's turn-off reason tells which.
	 */
	int ret = pmic_power_off();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed (%d)", ret);
	hal_pmic_wdt_force_off();
}
