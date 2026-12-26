/* SPDX-License-Identifier: MIT */
/* S66 EELITE version 0: the battery (doc/hw/sgold-s66-power.md) and the board temperature
 * (doc/hw/sgold-s66-charging.md), and the charging tick's samples. */
#include <errno.h>
#include <stddef.h>
#include <board.h>
#include <hal/charge_tick.h>
#include <hal/sgold.h>
#include <hal/sgold_adc.h>
#include <platform/power.h>

#define FW89_SGOLD_NTC_IMPLEMENTATION
#include <fw89_sgold_ntc.h>

#include "eelite.h"

/* The EELITE bank also contains writable S66 sectors. Retain only the
 * validated values, never the eelite_find pointer into NOR. */
static struct {
	uint16_t low, mv, high, span;
} cal;

static struct power_temperature_cal temp_cal;
static const uint8_t *ntc;

static int word(const uint8_t *p) {
	return p[0] | (p[1] << 8);
}

int power_init(void) {
	/* The S65's and CX70's stocks keep the same EELITE bank at FE0000 (tools/sgold/full.py's stock map). */
	if (!hal_sgold_s66_like())
		return -ENODEV;
	if (cal.span)
		return 0;
	const uint8_t *ee = (const uint8_t *)(FW89_FLASH_BASE + 0xfe0000u);
	vibra_load(ee, 0x20000);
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

static int code_mv(uint16_t raw) {
	return cal.mv + ((int)raw - cal.high) * cal.span / (cal.high - cal.low);
}

int power_battery_read(struct power_battery *bat) {
	if (!cal.span)
		return -ENODEV;
	uint16_t raw;
	int ret = hal_s66_battery_adc(&raw);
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

/* The tick's M_1 samples through the same calibration as power_battery_read(). */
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
			int mv = raw[i].err < 0 || !cal.span ? -1 : code_mv(raw[i].normal);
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
