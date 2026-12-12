/* SPDX-License-Identifier: MIT */
/*
 * Battery voltage and switching off (doc/architecture.md section 6, "Power";
 * doc/hw/battery.md). powerd (T4.3) builds the gauge and the policies on top.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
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

/*
 * The board's battery gauge data (boards/<board>.toml [battery]; doc/hw/battery.md facts 15-19):
 * the stock's idle curve from mV to used capacity in per mille, rising in mV and ending at 0,
 * the cut-off where the battery is empty, and the voltage a normal start needs.
 */
struct power_battery_point {
	uint16_t mv;
	uint16_t used;
};
struct power_battery_profile {
	const struct power_battery_point *curve;
	unsigned int points;
	uint16_t cutoff_mv;
	uint16_t cutoff_loaded_mv; /* the stock's cut-off for a loaded battery */
	uint16_t start_min_mv;
};
void power_battery_profile(struct power_battery_profile *out);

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
 * The power audit (`fw89 power audit`, doc/powerd.md): the PMIC's power registers and the board's
 * power pins, read only. Each fills up to max entries and returns how many.
 */
struct power_audit_reg {
	uint8_t reg;
	const char *name;
	int value; /* 0..255, or a negative errno */
};
struct power_audit_pin {
	uint8_t pin;
	const char *name;
	uint32_t config; /* the pin's control register */
	bool level;
};
size_t power_audit_regs(struct power_audit_reg *out, size_t max);
size_t power_audit_pins(struct power_audit_pin *out, size_t max);

/*
 * Switches the phone off with the stock sequence (doc/hw/pmic.md, "Switching off"):
 * DSP down, SUPPLY_ENABLE_1 = 0x0D, backlight and panel off, PM_CHARGE_UC low, the PMIC's
 * switch-off request, then the watchdog switch-off loop. The caller syncs files first. Never
 * returns.
 */
void power_off(void) __attribute__((noreturn));
/*
 * Restarts the phone: PCM stopped (no DSP command), backlight off, a log line naming the method,
 * the console drained, then the stock's restart sequence and SCU reset (hal_scu_reset(); in a RAM
 * boot the phone comes back in its stock firmware). The caller syncs files first. Never returns.
 */
void power_restart(void) __attribute__((noreturn));

/*
 * Charger (doc/hw/charging.md). The state follows the stock's three values (fact 6); FW89 only
 * detects and reports, it never programs a charge current or sets CHARGE_CONTROL bit 3.
 */
enum power_charger {
	POWER_CHARGER_CHARGER = 1, /* IRQ_STATUS_1 bit 0 */
	POWER_CHARGER_USB = 2,     /* IRQ_STATUS_2 bit 4 */
	POWER_CHARGER_NONE = 3,
};

/* Events of one evaluation of the status bytes (charging.md fact 7), as a bit mask. */
enum {
	POWER_CHARGER_EVT_REMOVED = 1u << 0,     /* (a) back to "none" */
	POWER_CHARGER_EVT_CHARGER = 1u << 1,     /* (b) */
	POWER_CHARGER_EVT_USB = 1u << 2,         /* (c) */
	POWER_CHARGER_EVT_UNKNOWN4 = 1u << 3,    /* (d) IRQ_STATUS_2 bit 3, meaning unknown */
	POWER_CHARGER_EVT_SHORT = 1u << 4,       /* (e) supply short circuit: bit 3 cleared */
	POWER_CHARGER_EVT_UNEXPECTED = 1u << 5,  /* (f) unexpected charging: bit 3 cleared */
	POWER_CHARGER_EVT_OVERVOLTAGE = 1u << 6, /* (g) battery overvoltage: reported only */
	POWER_CHARGER_EVT_OVERTEMP = 1u << 7,    /* PMIC overtemperature: FW89 switches off */
};
/* The events after which the stock clears CHARGE_CONTROL bit 3 (fact 7 (e), (f)). */
#define POWER_CHARGER_EVT_CLEAR_BIT3 (POWER_CHARGER_EVT_SHORT | POWER_CHARGER_EVT_UNEXPECTED)

struct power_charger_event {
	uint32_t events;
	enum power_charger state; /* after the events */
};

/*
 * The stock's evaluation of IRQ_STATUS_1 and IRQ_STATUS_2 (fact 7): updates *state and returns
 * the events. Pure, for the host tests.
 */
uint32_t power_charger_eval(enum power_charger *state, uint8_t status1, uint8_t status2);

/* What started the phone, in the order of the stock's start-mode decision (fact 25). */
enum power_start {
	POWER_START_NONE,
	POWER_START_KEY,
	POWER_START_CHARGER,
	POWER_START_ALARM,
};
/* Pure: alarm, then key, then external power (charger state 1 or 2), else none. */
enum power_start power_start_decide(bool alarm, bool key, enum power_charger charger);
const char *power_start_name(enum power_start reason);
const char *power_charger_name(enum power_charger state);

/*
 * At board start, before the PMIC interrupt is enabled: PM_CHARGE_UC low, CHARGE_CONTROL bit 3
 * cleared, the stock's IRQ masks, the start read of the status bytes, the start reason, then the
 * PMIC interrupt. Returns 0 or a negative errno (the charger state stays "none" then).
 */
int power_charger_init(void);
/*
 * The charger thread's loop body: waits for the PMIC interrupt, reads and evaluates the status
 * bytes, clears bit 3 after the stock's fault events, and queues the events.
 */
void power_charger_service(void);
/* Whether the start read succeeded, and the current state. */
bool power_charger_known(void);
enum power_charger power_charger(void);
/* The next queued event, for powerd (T4.3). Returns false if the timeout passed first. */
bool power_charger_wait(struct power_charger_event *ev, uint32_t timeout_ms);
enum power_start power_start_reason(void);
