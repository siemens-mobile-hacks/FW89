/* SPDX-License-Identifier: MIT */
/* EELITE block 67, version 0, of the SGOLD phones: the battery (doc/hw/sgold-s66-power.md) and the board temperature
 * (doc/hw/sgold-s66-charging.md), and the charging tick's samples. */
#include <errno.h>
#include <stddef.h>
#include <board.h>
#include <hal/charge_tick.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/sgold_adc.h>
#include <hal/stm.h>
#include <platform/power.h>

#define FW89_SGOLD_NTC_IMPLEMENTATION
#include <fw89_sgold_ntc.h>

#include "adc_offset.h"
#include "eelite.h"

/* The EELITE bank also contains writable S66 sectors. Retain only the
 * validated values, never the eelite_find pointer into NOR. */
static struct {
	uint16_t low, mv, high, span;
} cal;

static struct power_temperature_cal temp_cal;
static struct power_light_scale light = {{100, 100, 100, 100, 100}, {100, 100, 100, 100, 100}};
static const uint8_t *ntc;

#define LIGHT_BLOCK 0x8Du

#define OFFSET_PAIRS     4u
#define OFFSET_EVERY_US  5000000u
#define OFFSET_LOG_CODES 3

/* The ADC's zero offset: measured on the temperature input, taken off the battery's codes. */
static struct {
	volatile bool known;
	volatile int codes; /* what is subtracted */
	int logged;
	uint32_t at;
} offset;

/*
 * The stock's cycle halves a sum that already has its last offset taken off, so what it subtracts
 * settles at two thirds of the real offset (doc/hw/sgold-s66-charging.md fact 19). FW89 takes off
 * the same from a positive one, and all of a negative one, where the stock reads the battery lower
 * than it is: so FW89 never reads it lower than the stock or than it is, and never charges further.
 */
static int offset_taken(int real) {
	return adc_offset_clamp(real > 0 ? real * 2 / 3 : real);
}

/* A failed conversion keeps the last offset, as the stock's; without a first one there is no battery
 * reading, so no charging. */
static int offset_update(void) {
	uint32_t now = hal_stm_us(), normal = 0, inverted = 0;
	if (offset.known && now - offset.at < OFFSET_EVERY_US)
		return 0;
	for (unsigned int i = 0; i < OFFSET_PAIRS; i++) {
		uint16_t n, v;
		int ret = hal_s66_temperature_adc(&n, &v);
		if (ret < 0)
			return offset.known ? 0 : ret;
		normal += n;
		inverted += v;
	}
	int real = adc_offset(normal / OFFSET_PAIRS, inverted / OFFSET_PAIRS), was = offset.logged;
	bool first = !offset.known;
	offset.codes = offset_taken(real);
	offset.at = now;
	offset.known = true;
	int moved = offset.codes - was;
	if (first || moved >= OFFSET_LOG_CODES || moved <= -OFFSET_LOG_CODES) {
		offset.logged = offset.codes;
		hal_log(real > ADC_OFFSET_LIMIT || real < -ADC_OFFSET_LIMIT ? HAL_LOG_WARN : HAL_LOG_INFO,
		        "power: adc offset %d codes (%lu, inverted %lu), %d taken off", real,
		        (unsigned long)(normal / OFFSET_PAIRS), (unsigned long)(inverted / OFFSET_PAIRS),
		        offset.codes);
	}
	return 0;
}

static int word(const uint8_t *p) {
	return p[0] | (p[1] << 8);
}

int power_init(void) {
	if (!hal_sgold_measures())
		return -ENODEV;
	if (cal.span)
		return 0;
	const uint8_t *ee = (const uint8_t *)(uintptr_t)fw89_board()->eelite;
	vibra_load(ee, 0x20000);
	struct eelite_block block;
	if (eelite_find(ee, 0x20000, LIGHT_BLOCK, &block) == 0 &&
	        power_light_scale_parse(block.data, block.size, &light))
		hal_log(HAL_LOG_INFO,
		        "power: light by battery voltage (EELITE 8D): display %u-%u-%u-%u-%u %%, keypad "
		        "%u-%u-%u-%u-%u %%",
		        light.display[0], light.display[1], light.display[2], light.display[3], light.display[4],
		        light.keypad[0], light.keypad[1], light.keypad[2], light.keypad[3], light.keypad[4]);
	struct eelite_block calibration;
	int ret = eelite_find(ee, 0x20000, 67, &calibration);
	if (ret < 0)
		return ret;
	if (calibration.version != 0 || calibration.size != 20)
		return -EINVAL;
	const uint8_t *p = calibration.data;
	power_temperature_cal_parse_sgold(p, calibration.size, calibration.version, &temp_cal);
	ntc = fw89_sgold_ntc; /* bundled and hash-checked at build time (tools/sgold/ntc.py) */
	int low = word(p), mv = word(p + 2), high = word(p + 4), span = word(p + 6);
	if (!low || low >= high || high > 4095 || mv < 3500 || mv > 5000 || !span || span >= mv)
		return -EINVAL;
	cal.low = low;
	cal.mv = mv;
	cal.high = high;
	cal.span = span;
	return 0;
}

const uint16_t *power_level_mv(void) {
	return fw89_board()->level_mv;
}

const struct power_light_scale *power_light_scale(void) {
	return &light;
}

/* The same line as SGOLD2's: mV = code * gain / 1000 - offset. */
void power_calibration_get(struct power_calibration *out) {
	*out = (struct power_calibration){.found = cal.span != 0};
	if (!cal.span)
		return;
	out->gain = (uint16_t)(cal.span * 1000 / (cal.high - cal.low));
	out->offset = cal.high * cal.span / (cal.high - cal.low) - cal.mv;
}

static int code_mv(uint16_t raw) {
	return cal.mv + ((int)raw - offset.codes - cal.high) * cal.span / (cal.high - cal.low);
}

int power_battery_read(struct power_battery *bat) {
	if (!cal.span)
		return -ENODEV;
	uint16_t raw;
	int ret = offset_update();
	if (ret < 0)
		return ret;
	ret = hal_s66_battery_adc(&raw);
	if (ret < 0)
		return ret;
	int mv = code_mv(raw);
	if (mv < 2000 || mv > 5000)
		return -ERANGE;
	*bat = (struct power_battery){.normal = raw, .mv = mv, .calibrated = true};
	return 0;
}

enum power_temperature_status power_temperature_status(void) {
	if (!temp_cal.found)
		return POWER_TEMP_NO_CALIBRATION;
	return ntc ? POWER_TEMP_OK : POWER_TEMP_NO_TABLE;
}

const char *power_temperature_status_name(enum power_temperature_status s) {
	switch (s) {
		case POWER_TEMP_OK:
			return "ok";
		case POWER_TEMP_NO_CALIBRATION:
			return "no EELITE 67 temperature";
		case POWER_TEMP_NO_TABLE:
			return "no NTC table in the image";
	}
	return "?";
}

uint32_t power_ntc_address(void) {
	return (uint32_t)(uintptr_t)ntc;
}

void power_temperature_cal_get(struct power_temperature_cal *out) {
	*out = temp_cal;
}

int power_temperature_read(struct power_temperature *t) {
	if (!cal.span)
		return -ENODEV;
	int ret = hal_s66_temperature_adc(&t->normal, &t->inverted);
	if (ret < 0)
		return ret;
	t->code = power_temperature_code(t->normal, t->inverted);
	t->dk = 0;
	if (power_temperature_status() != POWER_TEMP_OK)
		return -ENOENT;
	t->dk = power_temperature_dk(t->code, &temp_cal, ntc);
	return 0;
}

/* The tick's M_1 samples through the same offset and calibration as power_battery_read(). */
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
			int mv = raw[i].err < 0 || !cal.span || !offset.known ? -1 : code_mv(raw[i].normal);
			out[n] = (struct power_tick_sample){.tick = raw[i].tick,
			        .mv = mv < 2000 || mv > 5000 ? -1 : mv,
			        .pulse = raw[i].level,
			        .burst = raw[i].burst,
			        .since_off = raw[i].since_off};
		}
		if (got < want)
			break;
	}
	return n;
}
