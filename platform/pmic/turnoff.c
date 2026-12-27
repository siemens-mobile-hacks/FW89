/* SPDX-License-Identifier: MIT */
/* What the PMIC's identity and TURNOFF_REASON say, the same on SGOLD and SGOLD2 (doc/hw/pmic.md facts
 * 20, 46). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <platform/pmic.h>
#include <platform/power.h>

void pmic_id_decode(uint8_t id, unsigned int *model, unsigned int *revision, bool *dialog) {
	*model = id & 0x07u;
	*revision = (id >> 3) & 0x0Fu;
	*dialog = (id & 0x80u) != 0;
}

/* doc/hw/pmic.md fact 20: one value per bit; with several bits, bit 3 wins, else undervoltage. */
enum pmic_turnoff pmic_turnoff_decode(uint8_t raw) {
	switch (raw) {
		case 0x00:
			return PMIC_TURNOFF_NO_REASON;
		case 0x01:
			return PMIC_TURNOFF_OVERVOLTAGE_VBATT;
		case 0x02:
			return PMIC_TURNOFF_WATCHDOG_MAX;
		case 0x04:
			return PMIC_TURNOFF_WATCHDOG_MIN;
		case 0x08:
			return PMIC_TURNOFF_BY_REGISTER;
		case 0x10:
			return PMIC_TURNOFF_UNDERVOLTAGE_REG1;
		case 0x20:
			return PMIC_TURNOFF_UNDERVOLTAGE_REG2A;
		case 0x40:
			return PMIC_TURNOFF_UNDERVOLTAGE_REG3;
		default:
			return (raw & 0x08u) != 0 ? PMIC_TURNOFF_BY_REGISTER : PMIC_TURNOFF_UNDERVOLTAGE_VBATT;
	}
}

const char *pmic_turnoff_name(uint8_t reason) {
	static const char *const names[] = {
	        "undefined",
	        "no-reason",
	        "undervoltage-vbatt",
	        "undervoltage-reg3",
	        "undervoltage-reg2a",
	        "undervoltage-reg1",
	        "by-register",
	        "watchdog-min",
	        "watchdog-max",
	        "overvoltage-vbatt",
	};

	return reason < sizeof(names) / sizeof(names[0]) ? names[reason] : NULL;
}

enum pmic_charger pmic_charger(void) {
	if (!power_charger_known())
		return PMIC_CHARGER_UNKNOWN;
	return power_charger() == POWER_CHARGER_NONE ? PMIC_CHARGER_ABSENT : PMIC_CHARGER_PRESENT;
}
