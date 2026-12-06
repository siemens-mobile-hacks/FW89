/* SPDX-License-Identifier: MIT */
/*
 * Battery voltage and switching off (doc/architecture.md section 6, "Power";
 * doc/hw/battery.md). powerd (T4.3) builds the gauge and the policies on top.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The phone's own ADC calibration for the battery input (EELITE block 67, read only). */
struct power_calibration {
	bool found;      /* block present and in a layout FW89 reads */
	uint8_t version; /* the block's version byte */
	uint16_t gain;   /* mV per 1000 codes */
	uint16_t offset; /* mV */
};

struct power_battery {
	int mv;          /* the battery voltage: calibrated if possible, else nominal */
	int mv_nominal;  /* through the board's divider and the ADC's nominal gain only */
	uint16_t normal; /* the two raw conversions of M_1 */
	uint16_t inverted;
	bool calibrated;
};

/* The ADC and the calibration. Returns 0 or a negative errno. */
int power_init(void);
void power_calibration_get(struct power_calibration *cal);
/* One battery reading. Returns 0 or a negative errno. */
int power_battery_read(struct power_battery *bat);

/* mV from a reading; pure, for the host tests. cal may be NULL. */
int power_battery_mv(uint16_t normal, uint16_t inverted, const struct power_calibration *cal);
int power_battery_mv_nominal(uint16_t normal, uint16_t inverted);
/* Parses EELITE block 67's contents (pure). */
void power_calibration_parse(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_calibration *cal);

/*
 * Switches the phone off: DSP down, backlight and panel off, the PMIC's switch-off request, then
 * the watchdog switch-off (doc/hw/pmic.md, "Switching off"). The caller syncs files first. Never
 * returns.
 */
void power_off(void) __attribute__((noreturn));
