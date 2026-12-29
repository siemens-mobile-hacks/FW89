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

#include <board.h>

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
 * facts 25-36, the table "What FW89 does for each identification"): the descriptor's table
 * (struct fw89_board_pmic_stock, from boards/<board>.toml [[pmic.stock]]; D84).
 */
const struct fw89_board_pmic_stock *hal_pmic_stock_for(uint8_t type);
/* For hal_pmic_type(); before the identification was read, the unknown type's. */
const struct fw89_board_pmic_stock *hal_pmic_stock(void);

/*
 * Like the stock firmware (doc/hw/charging.md fact 2), CHARGE_CONTROL (0x10) is never written
 * whole: hal_pmic_write() and hal_pmic_write_seq() refuse it, and hal_pmic_update() refuses its
 * bits 2 and 5. All three return -EPERM then, without an I2C transfer.
 */
int hal_pmic_read(uint8_t reg, uint8_t *value);
int hal_pmic_write(uint8_t reg, uint8_t value);
/* reg = (reg & ~mask) | (bits & mask), read and written under the lock. */
int hal_pmic_update(uint8_t reg, uint8_t mask, uint8_t bits);
/* Keep VREGUSB on and control the external D+ pull-up. Check the readback. */
int hal_pmic_usb(bool attach);
/* Writes {register, value} pairs in order, without another user's access in between. */
int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n);
/*
 * A write the stock audio-routing script makes (platform/audio, D85) to the audio block,
 * 0x40-0x5C; -EPERM for any other register. RAM-boot images take any value here: the script is
 * the stock's own source of these writes (doc/ramboot.md, "PMIC allow-list").
 */
#define HAL_PMIC_SCRIPT_FIRST 0x40u
#define HAL_PMIC_SCRIPT_LAST  0x5Cu
int hal_pmic_script_write(uint8_t reg, uint8_t value);

/* TURNOFF_REASON (0x05): why the PMIC last switched the phone off. */
int hal_pmic_turnoff_reason(uint8_t *reason);
/* IRQ_STATUS_1 and IRQ_STATUS_2 (latched events). */
int hal_pmic_irq_status(uint8_t status[2]);
/*
 * What the PMIC held at the first contact, before the start values were written; makes that contact
 * if there was none. type is the stock's, HAL_PMIC_TYPE_UNKNOWN for a part this phone's doesn't
 * know. A negative errno when the PMIC doesn't answer.
 */
struct hal_pmic_first {
	uint8_t id, type, turnoff;
	bool turnoff_read;
};
int hal_pmic_first_contact(struct hal_pmic_first *first);
/*
 * The start's status read, whose events are from before it and count for nothing (doc/hw/charging.md
 * fact 27). SGOLD writes the masks before it, as its stocks do, and leaves an unknown part alone
 * (-ENODEV); on SGOLD2 the charger writes them later.
 */
int hal_pmic_start_status(uint8_t status[2]);
/*
 * The stock power-off request: POWER (0x0E) |= POWEROFF (doc/hw/pmic.md fact 9). On success the
 * PMIC may cut the supplies; the caller stops everything and waits.
 */
int hal_pmic_power_off(void);
/*
 * SUPPLY_ENABLE_1 with the SIM's supply off, the value the stock firmwares write at start and at
 * switch-off (pmic.md facts 4, 13-14; 0x0D, on the EL71 0x00 for an unknown type, fact 28).
 */
int hal_pmic_switch_off_supplies(void);
/* Restart only. Block later SIM rail enables until reset. */
int hal_pmic_inhibit_sim(void);
/*
 * What the stock writes for the PMIC's type right after identifying it (doc/hw/pmic.md facts 25, 36;
 * the descriptor's start[]): the supplies with the SIM's off, their voltages, the light block with its
 * boost off. *regs gets the {register, value} pairs and before[i] what register i read first. How many
 * there are or a negative errno; 0 on SGOLD, whose first contact has written them.
 */
#define HAL_PMIC_START_MAX (sizeof(((struct fw89_board_pmic_stock *)0)->start) / 2u)
int hal_pmic_start_values(const uint8_t (**regs)[2], uint8_t *before);
/* S75 only, once at boot before SIM, audio and cable detection (doc/hw/usb.md). */
int hal_pmic_usb_boot(void);
/*
 * The stock S68's and S75's boot image near the supplies:
 * SUPPLY_ENABLE_2 (0x07) = 0x09, 0x0D = 0x00, POWER (0x0E) = 0x10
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
 * Crash melody on PM_RINGIN (D101). A panic uses polled I2C and busy waits with the watchdog
 * served. The console preview sleeps and restores the route. RAM boots return -EPERM.
 * SGOLD phones other than the S66 keep the long click (doc/hw/pmic.md fact 45).
 */
int hal_pmic_crash_beep(bool panic);
/*
 * The stock's click on a key press (doc/hw/pmic.md fact 39; pmic-stock-writes.md): the key-click
 * generator, AMPLIFIER_GAIN_2 = 0x62 (tone level 1), TONE_CONTROL = 0x67 (modulation 3, duration
 * code 7) and KEY_CLICK_EN added to MONO_CONTROL's routing. The PMIC clears KEY_CLICK_EN when the
 * click has played, so nothing switches it off. 0, or a negative errno.
 */
int hal_pmic_key_click(void);

/*
 * Charger (doc/hw/charging.md). IRQ_MASK_1 = 0x0A and IRQ_MASK_2 = 0x40, the stock's start-up
 * masks (fact 5).
 */
int hal_pmic_irq_masks_init(void);
/* CHARGE_CONTROL bit 3 cleared with a read-modify-write, as the stock does (facts 1, 10-12). */
int hal_pmic_charge_bit3_clear(void);
/* PM_CHARGE_UC (GPIO 44) as an output, low (fact 18). */
void hal_pmic_charge_uc_low(void);
/* For the test of a hang in the switch-off: takes the bus lock and doesn't return. */
void hal_pmic_stick(void) __attribute__((noreturn));
/* PM_CHARGE_UC high: the charge gate on (facts 17, 48). Low instead after a crash. */
void hal_pmic_charge_uc_high(void);
/* False, and nothing written, until one of the two above has driven the pin: on boards whose charging
 * isn't decoded it may be something else (hal_charge_crash_stop()). */
bool hal_pmic_charge_uc_is_high(void);
/* Until the reset: a hang's report can return to the running phone, whose charging then goes on. */
void hal_pmic_charge_uc_crash_low(void);
/*
 * CHARGE_CONTROL's current bits as the stock's PASIC_SetChargeCurrent writes them (facts 16,
 * 48): clear, then set, each a read-modify-write; *now (NULL ok) the register read back. Only
 * bits 0, 1, 4 and 7; -EINVAL for others, -EPERM in RAM-boot images (D38).
 */
int hal_pmic_charge_current(uint8_t clear, uint8_t set, uint8_t *now);
/*
 * The S75's and S68's form (charging.md fact 66): VALUE written to CHARGE_CONTROL once, a plain
 * write, then read back to *now (NULL ok). Only bits 0, 1, 4 and 7; -EINVAL for others, -EPERM
 * in RAM-boot images (D38).
 */
int hal_pmic_charge_write(uint8_t value, uint8_t *now);
/*
 * The PMIC interrupt (VIC 56, SCU PM_INT, rising edge; fact 5). handler runs in interrupt
 * context and must not touch the PMIC: it wakes a thread that calls hal_pmic_irq_status().
 * Returns 0 or a negative errno.
 */
typedef void (*hal_pmic_irq_handler_t)(void *arg);
int hal_pmic_irq_attach(hal_pmic_irq_handler_t handler, void *arg);
