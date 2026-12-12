/* SPDX-License-Identifier: MIT */
/* PMIC identity, start-up record and switch-off (doc/hw/pmic.md). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/pmic.h>
#include <platform/power.h>

static struct pmic_boot boot;
static bool done;

void pmic_id_decode(uint8_t id, unsigned int *model, unsigned int *revision, bool *dialog) {
	*model = id & 0x07u;
	*revision = (id >> 3) & 0x0Fu;
	*dialog = (id & 0x80u) != 0;
}

/* Facts 2 and 16: the signatures (model and vendor bits) the stock firmware supports. */
static bool known_id(uint8_t id) {
	switch (id & 0x87u) {
		case 0x84:
		case 0x04:
		case 0x85:
		case 0x05:
		case 0x86:
			return true;
#ifndef FW89_BOARD_S75
		case 0x06:
			return true;
#endif
		default:
			return false;
	}
}

int pmic_init(void) {
	if (done)
		return boot.known ? 0 : -ENODEV;

	int ret = hal_pmic_init();
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "pmic: no answer: %d", ret);
		return ret;
	}
	boot.id = hal_pmic_id();
	boot.known = known_id(boot.id);
	boot.turnoff_read = hal_pmic_turnoff_reason(&boot.turnoff) == 0;
	if (!boot.turnoff_read)
		boot.turnoff = 0xFF;
	if (hal_pmic_irq_status(boot.irq) < 0)
		boot.irq[0] = boot.irq[1] = 0xFF;
	done = true;

	unsigned int model, revision;
	bool dialog;
	pmic_id_decode(boot.id, &model, &revision, &dialog);
	const char *why =
	        boot.turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(boot.turnoff)) : NULL;
	hal_log(boot.known ? HAL_LOG_INFO : HAL_LOG_ERR,
	        "pmic: id 0x%02x (%s model %u revision %u)%s, last turn-off 0x%02x %s", boot.id,
	        dialog ? "Dialog" : "ST", model, revision, boot.known ? "" : " not supported",
	        boot.turnoff, why ? why : "unknown");
	if (!boot.known)
		return -ENODEV;

	uint8_t before = 0;
	ret = hal_pmic_supply_control_init(&before);
	if (ret == 0)
		hal_log(HAL_LOG_INFO, "pmic: SUPPLY_CONTROL_1 0x%02x, now 0xff as the stock", before);
	else if (ret != -ENOTSUP)
		hal_log(HAL_LOG_ERR, "pmic: SUPPLY_CONTROL_1 not set: %d", ret);
	return 0;
}

const struct pmic_boot *pmic_boot_info(void) {
	return &boot;
}

int pmic_turnoff_read(uint8_t *raw) {
	return hal_pmic_turnoff_reason(raw);
}

int pmic_stock_boot_rest(uint8_t before[3]) {
	return hal_pmic_stock_boot_rest(before);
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

int pmic_power_off(void) {
	return hal_pmic_power_off();
}
