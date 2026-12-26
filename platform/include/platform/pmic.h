/* SPDX-License-Identifier: MIT */
/*
 * The PMIC's identity and its record of the last switch-off (doc/hw/pmic.md). pmic_init() runs
 * once at board start; the turn-off reason is read there, before anything else can change it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The stock firmware's turn-off reasons (doc/hw/pmic.md fact 6), decoded as in fact 20. */
enum pmic_turnoff {
	PMIC_TURNOFF_UNDEFINED = 0,
	PMIC_TURNOFF_NO_REASON = 1,
	PMIC_TURNOFF_UNDERVOLTAGE_VBATT = 2,
	PMIC_TURNOFF_UNDERVOLTAGE_REG3 = 3,
	PMIC_TURNOFF_UNDERVOLTAGE_REG2A = 4,
	PMIC_TURNOFF_UNDERVOLTAGE_REG1 = 5,
	PMIC_TURNOFF_BY_REGISTER = 6,
	PMIC_TURNOFF_WATCHDOG_MIN = 7,
	PMIC_TURNOFF_WATCHDOG_MAX = 8,
	PMIC_TURNOFF_OVERVOLTAGE_VBATT = 9,
};

/* What powered the phone up. Only what the PMIC reports is known (doc/hw/pmic.md). */
enum pmic_charger {
	PMIC_CHARGER_UNKNOWN, /* the PMIC didn't answer at start (doc/hw/charging.md) */
	PMIC_CHARGER_ABSENT,
	PMIC_CHARGER_PRESENT,
};

struct pmic_boot {
	uint8_t id;        /* IDENTIFICATION */
	uint8_t turnoff;   /* TURNOFF_REASON at start, raw */
	bool turnoff_read; /* turnoff holds what the PMIC answered */
	uint8_t irq[2];    /* IRQ_STATUS_1/2 at start */
	uint8_t type;      /* the stock firmware's type (hal_pmic_type_of) */
	bool known;        /* the type isn't the stock's "unknown" (FW89 runs on either way) */
};

/*
 * PMIC access, the start-up record and, as the stock, its start values for the type. Every
 * identification is accepted, as the stock accepts it (doc/hw/pmic.md fact 35). Returns 0 or the
 * negative errno of a PMIC that doesn't answer.
 */
int pmic_init(void);
const struct pmic_boot *pmic_boot_info(void);
/* "watchdog-max" etc.; NULL for a code the stock firmware doesn't name. */
const char *pmic_turnoff_name(uint8_t reason);
/* TURNOFF_REASON as it reads now (the start-up record keeps the first read). */
int pmic_turnoff_read(uint8_t *raw);
/* S68, S75: 0x07 = 0x09, 0x0D = 0x00, 0x0E = 0x10 as their stock boot writes them, for the SIM
 * test (doc/hw/sim.md fact 20); before gets the values read first. -ENOTSUP on the EL71. */
int pmic_stock_boot_rest(uint8_t before[3]);
/* The stock firmware's reason for a raw TURNOFF_REASON value, which holds one bit per cause. */
enum pmic_turnoff pmic_turnoff_decode(uint8_t raw);
/* Model, revision and vendor of an identification byte. */
void pmic_id_decode(uint8_t id, unsigned int *model, unsigned int *revision, bool *dialog);
enum pmic_charger pmic_charger(void);
/* The PMIC's switch-off request (POWER.POWEROFF). Returns 0 or a negative errno. */
int pmic_power_off(void);
/* FW89's crash sound without a crash (`fw89 crash-beep`): 0, a negative errno, -EPERM in a RAM
 * boot (doc/hw/pmic.md "Crash sound"). */
int pmic_crash_beep(void);
