/* SPDX-License-Identifier: MIT */
/*
 * The D1094 PMIC's register access (doc/hw/pmic.md). Every PMIC user (hal/light,
 * hal/pmic_audio, platform/pmic) goes through these calls: they share one lock, so a
 * read-modify-write or a register sequence is never interleaved with another user's writes.
 * Calls block on a mutex: not from interrupt context.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* I2C and the lock; reads the identification once. Safe to call more than once. */
int hal_pmic_init(void);
/* The identification register as read by hal_pmic_init (0 before it succeeded). */
uint8_t hal_pmic_id(void);

/*
 * The stock firmware's PMIC type (doc/hw/pmic.md fact 16): from the identification's model and
 * vendor bits, 0 (0x84), 1 (0x04), 2 (0x85), 3 (0x05), 4 (0x86), on the EL71 also 5 (0x06),
 * anything else HAL_PMIC_TYPE_UNKNOWN, with which the stock runs on (fact 35).
 */
#define HAL_PMIC_TYPE_UNKNOWN 0x0Fu
/* hal_pmic_type() before the identification was read. */
#define HAL_PMIC_TYPE_NONE 0xFFu
uint8_t hal_pmic_type_of(uint8_t id);
uint8_t hal_pmic_type(void);

/*
 * The values the stock firmware writes that depend on the type, on this board (doc/hw/pmic.md
 * facts 25-36, the table "What FW89 does for each identification").
 */
struct hal_pmic_stock {
	uint8_t supplies_card_off; /* SUPPLY_ENABLE_1 with the SIM's supply off: start, switch-off */
	uint8_t supplies_card_on;  /* ... and on */
	uint8_t light_idle;        /* LIGHT_CONTROL, backlight boost off */
	uint8_t light_boost;       /* LIGHT_CONTROL, boost on */
	uint8_t rf_voltage[2];     /* RF_VOLTAGE with VRF1, then with VRF2, at the radio's start */
	uint8_t switch_mux_5_mask; /* what SWITCH_MUX_5 keeps of a value */
	bool supply_control_set;   /* SUPPLY_CONTROL_1 is written at start, with: */
	uint8_t supply_control;
};
const struct hal_pmic_stock *hal_pmic_stock_for(uint8_t type);
/* For hal_pmic_type(); before the identification was read, the unknown type's. */
const struct hal_pmic_stock *hal_pmic_stock(void);

/*
 * Like the stock firmware (doc/hw/charging.md fact 2), CHARGE_CONTROL (0x10) is never written
 * whole: hal_pmic_write() and hal_pmic_write_seq() refuse it, and hal_pmic_update() refuses its
 * bits 2 and 5. All three return -EPERM then, without an I2C transfer.
 */
int hal_pmic_read(uint8_t reg, uint8_t *value);
int hal_pmic_write(uint8_t reg, uint8_t value);
/* reg = (reg & ~mask) | (bits & mask), read and written under the lock. */
int hal_pmic_update(uint8_t reg, uint8_t mask, uint8_t bits);
/* Writes {register, value} pairs in order, without another user's access in between. */
int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n);

/* TURNOFF_REASON (0x05): why the PMIC last switched the phone off. */
int hal_pmic_turnoff_reason(uint8_t *reason);
/* IRQ_STATUS_1 and IRQ_STATUS_2 (latched events). */
int hal_pmic_irq_status(uint8_t status[2]);
/*
 * The stock power-off request: POWER (0x0E) |= POWEROFF (doc/hw/pmic.md fact 9). On success the
 * PMIC may cut the supplies; the caller stops everything and waits.
 */
int hal_pmic_power_off(void);
/*
 * SUPPLY_ENABLE_1 with the SIM's supply off, the value the stock firmwares write at switch-off
 * (pmic.md facts 13-14; 0x0D, on the EL71 0x00 for an unknown type, fact 28).
 */
int hal_pmic_switch_off_supplies(void);
/*
 * SUPPLY_CONTROL_1 (0x09: VREG1_MODE, the VREG2/VREG3 levels, STEPDOWN_MODE) as the stock writes
 * it at start: 0xFF on the S75 and S68 (doc/hw/pmic.md facts 23, 36), 0xB7 on the EL71 for
 * types 0 and 1 (fact 25). before gets the value read first. Returns -ENOTSUP where the stock
 * doesn't write it (the EL71's other types).
 */
int hal_pmic_supply_control_init(uint8_t *before);
/*
 * The rest of the stock S68's and S75's boot image near the supplies, which FW89 otherwise
 * leaves at power-on values: SUPPLY_ENABLE_2 (0x07) = 0x09, 0x0D = 0x00, POWER (0x0E) = 0x10
 * (doc/hw/sim.md fact 20). Only for the owner's SIM test (`fw89 sim pmic-stock`); before gets
 * the three values read first. -ENOTSUP on the EL71, whose stock never writes 0x0D or 0x0E.
 */
int hal_pmic_stock_boot_rest(uint8_t before[3]);
/*
 * The radio's rails as the stock turns them on (doc/hw/gsm-l1-rf.md fact 3, pmic.md fact 28):
 * RF_VOLTAGE for VRF1, RF_ENABLE VRF1, RF_VOLTAGE with VRF2, RF_ENABLE VRF1 and VRF2.
 */
int hal_pmic_rf_supplies_on(void);

/*
 * Charger (doc/hw/charging.md). IRQ_MASK_1 = 0x0A and IRQ_MASK_2 = 0x40, the stock's start-up
 * masks (fact 5).
 */
int hal_pmic_irq_masks_init(void);
/* CHARGE_CONTROL bit 3 cleared with a read-modify-write, as the stock does (facts 1, 10-12). */
int hal_pmic_charge_bit3_clear(void);
/* PM_CHARGE_UC (GPIO 44) as an output, low (fact 18). */
void hal_pmic_charge_uc_low(void);
/*
 * The PMIC interrupt (VIC 56, SCU PM_INT, rising edge; fact 5). handler runs in interrupt
 * context and must not touch the PMIC: it wakes a thread that calls hal_pmic_irq_status().
 * Returns 0 or a negative errno.
 */
typedef void (*hal_pmic_irq_handler_t)(void *arg);
int hal_pmic_irq_attach(hal_pmic_irq_handler_t handler, void *arg);
