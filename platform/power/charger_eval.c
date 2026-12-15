/* SPDX-License-Identifier: MIT */
/* The stock's charger rules and start-mode order (doc/hw/charging.md facts 7, 25). Pure. */
#include <stdbool.h>
#include <stdint.h>

#include <platform/power.h>

/* IRQ_STATUS_1 and IRQ_STATUS_2 bits (charging.md fact 7). */
#define S1_CHARGER     (1u << 0)
#define S1_OVERTEMP    (1u << 2)
#define S2_SHORT       (1u << 1)
#define S2_UNEXPECTED  (1u << 2)
#define S2_UNKNOWN4    (1u << 3)
#define S2_USB         (1u << 4)
#define S2_OVERVOLTAGE (1u << 5)

uint32_t power_charger_eval(enum power_charger *state, uint8_t status1, uint8_t status2) {
	uint32_t ev = 0;

	if (*state != POWER_CHARGER_NONE && !(status1 & S1_CHARGER) && !(status2 & S2_USB)) {
		*state = POWER_CHARGER_NONE;
		ev |= POWER_CHARGER_EVT_REMOVED;
	}
	if ((status1 & S1_CHARGER) && *state != POWER_CHARGER_CHARGER) {
		*state = POWER_CHARGER_CHARGER;
		ev |= POWER_CHARGER_EVT_CHARGER;
	}
	if ((status2 & S2_USB) && *state != POWER_CHARGER_USB) {
		*state = POWER_CHARGER_USB;
		ev |= POWER_CHARGER_EVT_USB;
	}
	if (status2 & S2_UNKNOWN4)
		ev |= POWER_CHARGER_EVT_UNKNOWN4;
	if (status2 & S2_SHORT)
		ev |= POWER_CHARGER_EVT_SHORT;
	if (status2 & S2_UNEXPECTED)
		ev |= POWER_CHARGER_EVT_UNEXPECTED;
	if (status2 & S2_OVERVOLTAGE)
		ev |= POWER_CHARGER_EVT_OVERVOLTAGE;
	if (status1 & S1_OVERTEMP)
		ev |= POWER_CHARGER_EVT_OVERTEMP;
	return ev;
}

unsigned int power_charge_code(unsigned int ma) {
	static const unsigned int floor_ma[] = {75, 150, 300, 400, 500};
	unsigned int code = 0;

	while (code < sizeof(floor_ma) / sizeof(floor_ma[0]) && ma >= floor_ma[code])
		code++;
	return code;
}

#define BIT4     (1u << 4)
#define CURRENT  0x03u
#define PROGRAM  0x80u

bool power_charge_bits(unsigned int code, enum power_charger state, uint8_t *clear, uint8_t *set) {
	if (code < 1 || code > 5)
		return false;
	if (state == POWER_CHARGER_CHARGER) {
		*clear = (uint8_t)(code == 5 ? PROGRAM | BIT4 : CURRENT | BIT4);
		*set = (uint8_t)(code == 5 ? 0 : PROGRAM | (code - 1));
		return true;
	}
	if (state == POWER_CHARGER_USB && code != 5) {
		*clear = CURRENT;
		*set = (uint8_t)(PROGRAM | BIT4 | (code - 1));
		return true;
	}
	return false;
}

enum power_start power_start_decide(bool alarm, bool key, enum power_charger charger) {
	if (alarm)
		return POWER_START_ALARM;
	if (key)
		return POWER_START_KEY;
	if (charger == POWER_CHARGER_CHARGER || charger == POWER_CHARGER_USB)
		return POWER_START_CHARGER;
	return POWER_START_NONE;
}

const char *power_start_name(enum power_start reason) {
	switch (reason) {
		case POWER_START_KEY:
			return "key";
		case POWER_START_CHARGER:
			return "charger";
		case POWER_START_ALARM:
			return "alarm";
		default:
			return "none";
	}
}

const char *power_charger_name(enum power_charger state) {
	switch (state) {
		case POWER_CHARGER_CHARGER:
			return "charger";
		case POWER_CHARGER_USB:
			return "usb";
		default:
			return "none";
	}
}
