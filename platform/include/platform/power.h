/* SPDX-License-Identifier: MIT */
/*
 * Battery voltage and switching off (doc/architecture.md section 6, "Power";
 * doc/hw/battery.md). powerd builds the gauge and the policies on top.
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
	int offset;      /* mV */
};

struct power_battery {
	int mv;          /* the battery voltage: calibrated if possible, else nominal */
	int mv_nominal;  /* through the board's divider and the ADC's nominal gain only */
	uint16_t normal; /* the two raw conversions of M_1 */
	uint16_t inverted;
	bool calibrated;
	bool burst;      /* taken in a transmit burst: lower than the battery is between them */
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
	uint16_t cutoff_floor_mv; /* the stock's lowest loaded cut-off: empty at any load */
	uint16_t start_min_mv;
	/* How the cut-offs follow the drop in transmit bursts (facts 48-51): the board's; loaded_mv 0
	   where they don't. The rows by band: 900/850, 1800, 1900. */
	struct power_battery_adapt {
		uint16_t loaded_mv, loaded_max_mv, idle_min_mv, idle_max_mv;
		uint16_t drop[3][6], drop_low[3], drop_max[3];
	} adapt;
};
/* The two cut-offs, mV; both 0: unknown. */
struct power_battery_cutoffs {
	uint16_t idle, loaded;
};
/* The ones the phone's stock firmware last adapted, from its EEPROM's EEFULL block 0x13E5 (fact 51):
   read, never written. Both 0 without a block. */
struct power_battery_cutoffs power_battery_stock_cutoffs(void);

/*
 * The backlight's share of its level by battery voltage, from EELITE block 0x8D (doc/hw/backlight.md
 * fact 14): percent at 3500, 3900, 4300, 4700 and 5100 mV for the display and the keypad.
 */
#define POWER_LIGHT_STEPS 5u
struct power_light_scale {
	uint8_t display[POWER_LIGHT_STEPS], keypad[POWER_LIGHT_STEPS];
};
/* False, and 100 % everywhere, for a block that is short or has a value above 100. Pure. */
bool power_light_scale_parse(const uint8_t *data, uint32_t size, struct power_light_scale *scale);
/* Linear between the steps. Pure. */
unsigned int power_light_percent(const uint8_t steps[POWER_LIGHT_STEPS], int mv);
/* This phone's, read by power_init(). */
const struct power_light_scale *power_light_scale(void);
void power_battery_profile(struct power_battery_profile *out);
/* SGOLD: the voltages below which the phone shows 100, 95 ... 10, 9 ... 0 %, NULL for the S66's. */
const uint16_t *power_level_mv(void);

/* The ADC and the calibration. Returns 0 or a negative errno. */
int power_init(void);
void power_calibration_get(struct power_calibration *cal);
/* One battery reading. Returns 0 or a negative errno. */
int power_battery_read(struct power_battery *bat);
/* The readings taken in transmit bursts since the last call (hal/adc_burst.h): their number, and the
   lowest, mV. SGOLD2 only. */
unsigned int power_battery_burst_low(int *mv);

/* mV from a reading; pure, for the host tests. cal may be NULL. */
int power_battery_mv(uint16_t normal, uint16_t inverted, const struct power_calibration *cal);
int power_battery_mv_nominal(uint16_t normal, uint16_t inverted);
/* Parses EEFULL block 0x13E5's contents (pure). */
void power_battery_cutoffs_parse(
        const uint8_t *data, uint32_t len, struct power_battery_cutoffs *out);
/* Parses EELITE block 67's contents (pure). */
void power_calibration_parse(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_calibration *cal);

/*
 * The board temperature (doc/hw/battery.md facts 28-35): the stock's AMC channel 3, the NTC beside
 * the VCXO, converted with the phone's own EELITE 67 entry of type 3 and the stock's NTC table, which
 * the image carries, bundled at build time (D124). Nothing of either is committed.
 */
#define POWER_NTC_POINTS 110u
#define POWER_NTC_BYTES  (2u * POWER_NTC_POINTS)

struct power_temperature_cal {
	bool found;      /* a type 3 entry FW89 reads */
	uint16_t gain;   /* per 1000 codes */
	uint16_t offset; /* subtracted modulo 2^16, as the stock does */
};

enum power_temperature_status {
	POWER_TEMP_OK,
	POWER_TEMP_NO_CALIBRATION, /* no usable type 3 entry in EELITE 67 */
	POWER_TEMP_NO_TABLE,       /* no NTC table with the accepted hash */
};

struct power_temperature {
	int dk;          /* the temperature in 0.1 K (0 C = 2730) */
	int code;        /* the normal code less the ADC's offset */
	uint16_t normal; /* the two raw conversions */
	uint16_t inverted;
};

/*
 * One reading. Returns 0, -ENOENT with status() saying why when the calibration or the table is
 * missing (the raw codes are filled in all the same), or a negative errno from the ADC.
 */
int power_temperature_read(struct power_temperature *t);
enum power_temperature_status power_temperature_status(void);
const char *power_temperature_status_name(enum power_temperature_status s);
/* Where the NTC table was found (0 when not), and the calibration. */
uint32_t power_ntc_address(void);
void power_temperature_cal_get(struct power_temperature_cal *cal);

/* Pure, for the host tests: block 67's last type 3 entry (fact 32). */
void power_temperature_cal_parse(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_temperature_cal *cal);
/* The normal code less the offset from the pair, clamped to +-30 (fact 30). */
int power_temperature_code(uint16_t normal, uint16_t inverted);
/* 0.1 K from a code through the calibration and the table (POWER_NTC_BYTES, facts 32-33). */
int power_temperature_dk(int code, const struct power_temperature_cal *cal, const uint8_t *ntc);
/* The table's shape (110 falling values, the last above 0), and its shape and hash. */
bool power_ntc_shape(const uint8_t *p);
bool power_ntc_accepted(const uint8_t *p);
/* The SGOLD stocks' (doc/hw/sgold-s66-charging.md): block 67 version 0's channel 3 gain and offset
   (+12, +14), and their table, which has equal neighbours: never rising, the last above 0. */
void power_temperature_cal_parse_sgold(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_temperature_cal *cal);
bool power_ntc_accepted_sgold(const uint8_t *p);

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
 * Charge-only mode's power state (doc/powerd.md, "Start, boot screen and charge-only mode"):
 * SUPPLY_ENABLE_1 = 0x0D, the value the stock writes at every start (doc/hw/pmic.md fact 4),
 * and the clock of the DSP that isn't booted gated (dsp_park()). Called before anything can
 * start the DSP; the normal start's audio set-up writes 0x1D after it. Returns the PMIC write's
 * result.
 */
int power_charge_only(void);
/*
 * Restarts the phone: PCM stopped (no DSP command), backlight off, a log line naming the method,
 * the console drained, then the stock's restart sequence and SCU reset (hal_scu_reset()).
 * RAM boot returns to the flash boot path. EL71 switches off if it cannot confirm boost off.
 * The caller syncs files first. Never returns.
 */
void power_restart(void) __attribute__((noreturn));
/* Whether this start followed a reset like power_restart()'s, with the PMIC on all along; *status is
 * SCU_RST_SR. On SGOLD2 only FW89's own restart counts, not the updater's. */
bool power_was_reset(uint32_t *status);

/*
 * Charger (doc/hw/charging.md). The state follows the stock's three values (fact 6). FW89 programs
 * the charge current as the stock EL71v45 does, for a wall charger only and only on a phone whose
 * stock charging is decoded (D98); it never sets CHARGE_CONTROL bit 3.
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
 * PMIC interrupt. After an I2C error the state is "none" until power_charger_service() has read the
 * status, which then also gives the start reason. Returns 0, or a negative errno if there is no
 * charger detection.
 */
int power_charger_init(void);
/*
 * The charger thread's loop body: waits for the PMIC interrupt, reads and evaluates the status
 * bytes, clears bit 3 after the stock's fault events, and queues the events. After an I2C error it
 * tries again until it has read them.
 */
void power_charger_service(void);
/* No thread runs power_charger_service(), error ret: FW89 wouldn't see the charger go, so it doesn't
 * charge (power_charge_supported()). A failed interrupt has the same effect by itself. */
void power_charger_unserviced(int ret);
/* Whether the status was read since the start, and the current state. */
bool power_charger_known(void);
enum power_charger power_charger(void);
/* The next queued event, for powerd. Returns false if the timeout passed first. */
bool power_charger_wait(struct power_charger_event *ev, uint32_t timeout_ms);
enum power_start power_start_reason(void);

/*
 * The stock's charge current code for a request in mA (charging.md fact 15): below 75 -> 0,
 * 75-149 -> 1, 150-299 -> 2, 300-399 -> 3, 400-499 -> 4, 500 and more -> 5 (no programmed limit).
 * Pure.
 */
unsigned int power_charge_code(unsigned int ma);
/*
 * The CHARGE_CONTROL bits PASIC_SetChargeCurrent clears and sets for code 1-5 in charger state
 * (charging.md facts 16, 48): state 1 codes 1-4 clear 0x13 and set 0x80 | (code - 1), code 5
 * clears 0x90; state 2 codes 1-4 clear 0x03 and set 0x90 | (code - 1), code 5 refused. False when
 * refused. Pure.
 */
bool power_charge_bits(unsigned int code, enum power_charger state, uint8_t *clear, uint8_t *set);
/*
 * Whether this phone may charge: its stock's charging is decoded (D98; every phone: the EL71,
 * the E71, the S75 and the S68, charging.md facts 28-66) and the image isn't a RAM boot (D38).
 */
bool power_charge_supported(void);
/* Whether USB power charges too, without a USB stack's negotiation (doc/hw/sgold-s66-charging.md,
 * "Power on the data connector"). */
bool power_charge_usb(void);
/* The SGOLD stock's pulse in ms (the battery row's +0x3C, doc/hw/sgold-s66-charging.md); 0 on the
   other phones. */
unsigned int power_charge_pulse_ms(void);
/* This SGOLD phone's regulator is the S65's form, not the S66's. */
bool power_charge_s65(void);
/*
 * powerd's charge request in mA (doc/powerd.md, "Charging supervision"), as the stock's callback
 * and PASIC_SetChargeCurrent (facts 15-17, 48): 0 drives PM_CHARGE_UC low and writes nothing;
 * any other request becomes code 1-5, writes CHARGE_CONTROL when the code differs from the last
 * one written (the EL71 and E71: the clear, then the set; the S75 and S68: the value once,
 * facts 16 and 66), and then drives PM_CHARGE_UC high. A USB supply, a phone that may not charge or a
 * failed write: PM_CHARGE_UC low and -EPERM or the write's errno. *code gets the code (NULL ok).
 */
int power_charge_request(unsigned int ma, unsigned int *code);
/*
 * The stock's OS tick while charging (D107; hal/charge_tick.h): started while a charger is in.
 * Its interrupt converts the battery at the end of the ticks whose slot of a lap is set in mask
 * (power_tick_sampling); power_tick_wait() waits for such a sample (false: a timeout or the tick
 * stopped) and power_tick_samples() takes them, calibrated.
 */
int power_tick_start(void);
void power_tick_stop(void);
/* The current off, and no charging again until the reset: for a switch-off, restart or update. */
void power_charge_end(void);
bool power_tick_wait(uint32_t timeout_ms);
void power_tick_sampling(const uint32_t *mask, unsigned int lap, bool on);

struct power_tick_sample {
	uint32_t tick;      /* ticks since the start */
	int mv;             /* < 0: the conversion failed */
	bool pulse;         /* PM_CHARGE_UC was high during the tick */
	bool burst;         /* taken during a transmit burst: lower than the battery is */
	uint32_t since_off; /* ticks since the current ended; 0 with it on; UINT32_MAX none yet */
};

/* Up to max samples, oldest first; *lost: those the queue dropped since the last call. */
unsigned int power_tick_samples(struct power_tick_sample *out, unsigned int max,
        unsigned int *lost);
/*
 * The pulsed path's timing in ticks (charging.md fact 55), after a non-zero power_charge_request():
 * PM_CHARGE_UC high for on ticks, low for off; off 0 keeps it high; on 0 stops the pulses and
 * leaves it at the request's level. On the SGOLD phones this call, not the request, raises
 * PM_CHARGE_UC, and every one with pulses starts them with the low phase, as their stocks do.
 * A request of 0 or a refused one stops them; another non-zero one leaves them running.
 */
void power_charge_pulse(unsigned int on, unsigned int off);
/* SGOLD: stops the pulses and leaves PM_CHARGE_UC as it is. */
void power_charge_hold(void);
/* For powerd's fake-charger (only debug builds call it): the charger state power_charge_request()
   uses; 0 the real one. */
void power_charger_fake(int state);
