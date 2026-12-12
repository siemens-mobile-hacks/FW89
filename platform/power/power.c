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
#include <hal/pmic.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/pmic.h>
#include <platform/power.h>

#include "eelite.h"

#define CALIBRATION_BLOCK 67u
#define RESTART_DRAIN_MS  500u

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
	dsp_pcm_shutdown();
	dsp_power_down();
	int ret = hal_pmic_switch_off_supplies();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: SUPPLY_ENABLE_1 failed (%d)", ret);
	display_backlight_set(0);
	display_sleep(true);
	hal_pmic_charge_uc_low();

	/* The stock order (doc/hw/pmic.md, "Switching off"): the request, then the watchdog loop. */
	ret = pmic_power_off();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed (%d)", ret);
	hal_pmic_wdt_force_off(ret == 0);
}

/* The stock's restart sends the DSP nothing; the reset stops it (doc/hw/watchdog.md fact 27). */
void power_restart(void) {
	dsp_pcm_shutdown();
	display_backlight_set(0);
	hal_log(HAL_LOG_INFO,
	        "power: restart: SCU reset as the stock's (PM_WADOG low >= 450 ms, caches and MMU off, "
	        "flash async, clocks on the oscillator)");
	platform_console_drain(RESTART_DRAIN_MS);
	hal_scu_reset();
}
