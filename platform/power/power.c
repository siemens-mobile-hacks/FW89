/* SPDX-License-Identifier: MIT */
/* Battery and temperature readings and switching off on the phone (platform/power.h). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/adc_burst.h>
#include <hal/charge_tick.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rtc.h>
#include <hal/tpu.h>
#include <hal/wdt.h>
#include <platform/console.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/flashmap.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <siegsm/sim.h>

#include "../dsp/stream.h"
#include "eelite.h"

#define CALIBRATION_BLOCK 67u
#define LIGHT_BLOCK       0x8Du
#define CUTOFFS_BLOCK     0x13E5u /* of EEFULL */
#define CUTOFFS_MAX       128u
#define RESTART_DRAIN_MS  500u
#define OFF_DRAIN_MS      30u
/* Longer than one block erase. */
#define FREEZE_MS         5000u

static struct power_calibration cal;
static struct power_temperature_cal temp_cal;
static struct power_light_scale light = {{100, 100, 100, 100, 100}, {100, 100, 100, 100, 100}};
static bool initialized;
static hal_mutex_t ntc_lock;
static bool ntc_searched;
static const uint8_t *ntc;

static void load_calibration(void) {
	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		struct eelite_block b;

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		vibra_load((const uint8_t *)(uintptr_t)r->start, r->size);
		int ret = eelite_find((const uint8_t *)(uintptr_t)r->start, r->size, CALIBRATION_BLOCK, &b);
		if (ret == 0) {
			power_calibration_parse(b.data, b.size, b.version, &cal);
			power_temperature_cal_parse(b.data, b.size, b.version, &temp_cal);
		}
#ifndef FW89_RAMBOOT /* whose PMIC writes are the stock's traced levels only (D38) */
		if (eelite_find((const uint8_t *)(uintptr_t)r->start, r->size, LIGHT_BLOCK, &b) == 0)
			power_light_scale_parse(b.data, b.size, &light);
#endif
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
	ret = hal_adc_burst_start(fw89_board()->adc_battery);
	if (ret < 0)
		return ret;
	hal_mutex_init(&ntc_lock);
	initialized = true;
	return 0;
}

/* The image's own copy of the stock's table (fact 33), bundled and hash-checked at build time
 * (D124): never read from the phone's flash. */
static const uint8_t *find_ntc(void) {
	struct dsp_stock_entry e;

	if (dsp_bundled_entry(DSP_STOCK_NTC_TABLE, 0, &e) == 0 && e.size == POWER_NTC_BYTES &&
	        power_ntc_shape(e.data))
		return e.data;
	return NULL;
}

static const uint8_t *ntc_table(void) {
	hal_mutex_lock(&ntc_lock);
	if (!ntc_searched) {
		ntc = find_ntc();
		ntc_searched = true;
	}
	hal_mutex_unlock(&ntc_lock);
	return ntc;
}

enum power_temperature_status power_temperature_status(void) {
	if (!temp_cal.found)
		return POWER_TEMP_NO_CALIBRATION;
	return initialized && ntc_table() ? POWER_TEMP_OK : POWER_TEMP_NO_TABLE;
}

const char *power_temperature_status_name(enum power_temperature_status s) {
	switch (s) {
		case POWER_TEMP_OK:
			return "ok";
		case POWER_TEMP_NO_CALIBRATION:
			return "no EELITE 67 type 3";
		case POWER_TEMP_NO_TABLE:
			return "no NTC table";
	}
	return "?";
}

uint32_t power_ntc_address(void) {
	return initialized ? (uint32_t)(uintptr_t)ntc_table() : 0;
}

void power_temperature_cal_get(struct power_temperature_cal *out) {
	*out = temp_cal;
}

int power_temperature_read(struct power_temperature *t) {
	if (!initialized)
		return -EINVAL;

	int ret = hal_adc_measure_temperature(&t->normal, &t->inverted);
	if (ret < 0)
		return ret;
	t->code = power_temperature_code(t->normal, t->inverted);
	t->dk = 0;
	if (power_temperature_status() != POWER_TEMP_OK)
		return -ENOENT;
	t->dk = power_temperature_dk(t->code, &temp_cal, ntc);
	return 0;
}

void power_calibration_get(struct power_calibration *out) {
	*out = cal;
}

int power_battery_read(struct power_battery *bat) {
	if (!initialized)
		return -EINVAL;

	bool burst = hal_tpu_transmitting();
	int ret = hal_adc_measure(fw89_board()->adc_battery, &bat->normal, &bat->inverted);
	if (ret < 0)
		return ret;
	bat->burst = burst || hal_tpu_transmitting();
	bat->calibrated = cal.found;
	bat->mv = power_battery_mv(bat->normal, bat->inverted, &cal);
	bat->mv_nominal = power_battery_mv_nominal(bat->normal, bat->inverted);
	return 0;
}

const struct power_light_scale *power_light_scale(void) {
	return &light;
}

struct power_battery_cutoffs power_battery_stock_cutoffs(void) {
	struct power_battery_cutoffs c = {0};
	uint8_t buf[CUTOFFS_MAX];
	uint32_t len;
	uint8_t version;

	for (size_t i = 0; i < fw89_board()->region_count; i++) {
		const struct fw89_board_region *r = &fw89_board()->regions[i];
		if (strcmp(r->name, "EEFULL") == 0 &&
		        eefull_read((const uint8_t *)(uintptr_t)r->start, r->size, CUTOFFS_BLOCK, buf,
		                sizeof(buf), &len, &version) == 0)
			power_battery_cutoffs_parse(buf, len, &c);
	}
	return c;
}

unsigned int power_battery_burst_low(int *mv) {
	uint16_t normal, inverted;
	unsigned int n = initialized ? hal_adc_burst_take(&normal, &inverted) : 0;
	if (n)
		*mv = power_battery_mv(normal, inverted, &cal);
	return n;
}

unsigned int power_tick_samples(struct power_tick_sample *out, unsigned int max,
        unsigned int *lost) {
	struct hal_charge_sample raw[8];
	unsigned int n = 0;
	if (lost)
		*lost = 0;
	while (n < max) {
		unsigned int want = max - n < 8 ? max - n : 8, l = 0;
		unsigned int got = hal_charge_tick_samples(raw, want, &l);
		if (lost)
			*lost += l;
		for (unsigned int i = 0; i < got; i++, n++) {
			out[n] = (struct power_tick_sample){.tick = raw[i].tick,
			        .mv = raw[i].err < 0 || !initialized
			                      ? -1
			                      : power_battery_mv(raw[i].normal, raw[i].inverted, &cal),
			        .pulse = raw[i].level,
			        .burst = raw[i].burst,
			        .since_off = raw[i].since_off};
		}
		if (got < want)
			break;
	}
	return n;
}

/* No erase or program of /data is cut by the power going: a cut erase leaves a half-erased block. */
static void stop_flash_writes(void) {
	int waited = flashmap_freeze(FREEZE_MS);
	if (waited < 0)
		hal_log(HAL_LOG_ERR, "power: a flash operation still running after %u ms", FREEZE_MS);
	else
		hal_log(HAL_LOG_INFO, "power: flash writes stopped (waited %d ms)", waited);
}

static _Noreturn void switch_off(bool drain) {
	power_charge_end();
	stop_flash_writes();
	hal_log(HAL_LOG_INFO, "power: off");
	/* The final watchdog loop masks IRQs. A full 256-byte TX queue needs 23 ms at
	   115200 baud. Never wait for the console on a low battery or a fault. */
	if (drain)
		platform_console_drain(OFF_DRAIN_MS);
	dsp_pcm_shutdown();
	dsp_power_down();
	int ret = hal_pmic_switch_off_supplies();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: SUPPLY_ENABLE_1 failed (%d)", ret);
	if (display_torch_available())
		(void)display_backlight_prepare_reset();
	else
		display_backlight_set(0);
	display_off();
	hal_pmic_charge_uc_low(); /* already, by power_charge_end(); here as in the stock */

	rtc_alarm_going_off();
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	/* The stock order (doc/hw/pmic.md, "Switching off"): the request, then the watchdog loop. */
	ret = pmic_power_off();
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "power: PMIC switch-off request failed (%d)", ret);
	hal_pmic_wdt_force_off(ret == 0);
}

void power_off(void) {
	switch_off(false);
}

void power_off_with_console_drain(void) {
	switch_off(true);
}

int power_charge_only(void) {
	int ret = hal_pmic_switch_off_supplies();
	int dsp = dsp_park();

	hal_log(ret < 0 ? HAL_LOG_ERR : HAL_LOG_INFO, "power: charge-only supplies %d dsp %d", ret,
	        dsp);
	return ret;
}

/* The stock's restart sends the DSP nothing; the reset stops it (doc/hw/watchdog.md fact 27). */
void power_restart(void) {
	power_charge_end();
	stop_flash_writes();
	dsp_pcm_shutdown();
	/* Allow one SIM answer timeout. A reset must not interrupt a live exchange. */
	int sim = sim_prepare_reset(2000);
	if (sim < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: SIM shutdown failed (%d), switching off", sim);
		power_off();
	}
	hal_log(HAL_LOG_INFO, "power: restart: SIM %s", sim ? "supply off" : "inactive");
	if (display_backlight_prepare_reset() < 0) {
		hal_log(HAL_LOG_ERR, "power: restart: boost not confirmed off, switching off");
		power_off();
	}
	hal_log(HAL_LOG_INFO,
	        "power: restart: SCU reset as the stock's (PM_WADOG low >= 450 ms, caches and MMU off, "
	        "flash async, clocks on the oscillator)");
	platform_console_drain(RESTART_DRAIN_MS);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0));
	hal_scu_reset();
}
