/* SPDX-License-Identifier: MIT */
/*
 * D1094 register access with one lock for every PMIC user (doc/hw/pmic.md). hal_i2c serialises
 * single transfers only; this lock also covers read-modify-write and register sequences.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/vibra.h>
#include <hal/pmic.h>
#include <peripheral/pmic/D1094XX.h>

#ifdef FW89_RAMBOOT
#include "pmic-allow.h"
#endif

#define PMIC FW89_BOARD_PMIC_I2C_ADDR

/* doc/hw/charging.md fact 2: the stock never writes these CHARGE_CONTROL bits. */
#define CHARGE_CONTROL_FORBIDDEN 0x24u
/* doc/hw/charging.md fact 5 */
#define IRQ_MASK_1_START 0x0Au
#define IRQ_MASK_2_START 0x40u
static hal_mutex_t lock;
static bool initialized, id_read, sim_inhibited;
static bool usb_active;
#define USB_SUPPLIES (D1094XX_SUPPLY_ENABLE_2_VREGUSB_EN | D1094XX_SUPPLY_ENABLE_2_USBHS1_EN)
static uint8_t id;

int hal_pmic_init(void) {
	if (!initialized) {
		int ret = hal_i2c_init();
		if (ret < 0)
			return ret;
		hal_mutex_init(&lock);
		initialized = true;
	}
	hal_mutex_lock(&lock);
	int ret = 0;
	if (!id_read) {
		uint8_t value;
		ret = hal_i2c_read_reg(PMIC, D1094XX_IDENTIFICATION, &value, 1);
		if (!ret) {
			id = value;
			id_read = true;
		}
	}
	hal_mutex_unlock(&lock);
	return ret;
}

void hal_pmic_stick(void) {
	hal_mutex_lock(&lock);
	for (;;)
		hal_msleep(1000);
}

uint8_t hal_pmic_id(void) {
	return id;
}

uint8_t hal_pmic_type(void) {
	return id_read ? hal_pmic_type_of(id) : HAL_PMIC_TYPE_NONE;
}

const struct fw89_board_pmic_stock *hal_pmic_stock(void) {
	return hal_pmic_stock_for(id_read ? hal_pmic_type_of(id) : HAL_PMIC_TYPE_UNKNOWN);
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	int ret = hal_i2c_read_reg(PMIC, reg, value, 1);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_inhibit_sim(void) {
	if (!initialized)
		return -EINVAL;
	if (!hal_mutex_timedlock(&lock, 100))
		return -ETIMEDOUT;
	sim_inhibited = true;
	hal_mutex_unlock(&lock);
	return 0;
}

/* Called under lock. The SIM supply, bit 4 (doc/hw/sim.md fact 1; "audio A" in the bsp before
 * dcbb44a). */
static int write_locked(uint8_t reg, uint8_t value) {
	if (usb_active && reg == D1094XX_SUPPLY_ENABLE_2)
		value |= USB_SUPPLIES;
	if (sim_inhibited && reg == D1094XX_SUPPLY_ENABLE_1 &&
	        (value & D1094XX_SUPPLY_ENABLE_1_VSIMREGA_EN))
		return -EPERM;
	return hal_i2c_write_reg(PMIC, reg, value);
}

/* S75v40 A025D408 starts the supply burst with 06=0D, 07=09. End it
 * before the RF register. Never repeat this on cable insertion, since
 * SUPPLY_ENABLE_1 also controls the SIM rail. */
int hal_pmic_usb_boot(void) {
	if (!fw89_board_is(FW89_PHONE_S75))
		return -ENOTSUP;
	if (!id_read)
		return -EINVAL;
	const uint8_t supplies[] = {D1094XX_SUPPLY_ENABLE_1, hal_pmic_stock()->supplies_card_off,
	        D1094XX_SUPPLY_ENABLE_2_VBUCK_EN | D1094XX_SUPPLY_ENABLE_2_VREGUSB_EN};
	uint8_t value[2];
	hal_mutex_lock(&lock);
	int ret = hal_i2c_write(PMIC, supplies, sizeof(supplies));
	if (!ret)
		ret = hal_i2c_read_reg(PMIC, supplies[0], value, sizeof(value));
	if (!ret && (value[0] != supplies[1] || value[1] != supplies[2]))
		ret = -EIO;
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_usb(bool attach) {
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	uint8_t supply;
	int ret = hal_i2c_read_reg(PMIC, D1094XX_SUPPLY_ENABLE_2, &supply, 1);
	uint8_t bits = attach ? USB_SUPPLIES : D1094XX_SUPPLY_ENABLE_2_VREGUSB_EN;
	if (!ret && (supply & USB_SUPPLIES) != bits) {
		supply = (supply & ~USB_SUPPLIES) | bits;
		ret = hal_i2c_write_reg(PMIC, D1094XX_SUPPLY_ENABLE_2, supply);
		if (!ret)
			ret = hal_i2c_read_reg(PMIC, D1094XX_SUPPLY_ENABLE_2, &supply, 1);
		if (!ret && (supply & USB_SUPPLIES) != bits)
			ret = -EIO;
	}
	usb_active = attach && !ret;
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	if (!initialized)
		return -EINVAL;
	if (reg == D1094XX_CHARGE_CONTROL)
		return -EPERM;
	hal_mutex_lock(&lock);
	int ret = write_locked(reg, value);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_update(uint8_t reg, uint8_t mask, uint8_t bits) {
	uint8_t v;

	if (!initialized)
		return -EINVAL;
	if (reg == D1094XX_CHARGE_CONTROL && (mask & CHARGE_CONTROL_FORBIDDEN) != 0)
		return -EPERM;
	hal_mutex_lock(&lock);
	int ret = hal_i2c_read_reg(PMIC, reg, &v, 1);
	if (ret == 0)
		ret = write_locked(reg, (uint8_t)((v & ~mask) | (bits & mask)));
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n) {
	int ret = 0;

	if (!initialized)
		return -EINVAL;
	for (size_t i = 0; i < n; i++)
		if (regs[i][0] == D1094XX_CHARGE_CONTROL)
			return -EPERM;
	hal_mutex_lock(&lock);
	for (size_t i = 0; i < n && ret == 0; i++)
		ret = write_locked(regs[i][0], regs[i][1]);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_script_write(uint8_t reg, uint8_t value) {
	if (!initialized)
		return -EINVAL;
	if (reg < HAL_PMIC_SCRIPT_FIRST || reg > HAL_PMIC_SCRIPT_LAST)
		return -EPERM;
	/* The stock's PASIC layer under the script: doc/hw/pmic.md fact 33. */
	if (reg == D1094XX_SWITCH_MUX_5)
		value &= hal_pmic_stock()->switch_mux_5_mask;
	hal_mutex_lock(&lock);
#ifdef FW89_RAMBOOT
	hal_pmic_allow_script(true);
#endif
	int ret = hal_i2c_write_reg(PMIC, reg, value);
#ifdef FW89_RAMBOOT
	hal_pmic_allow_script(false);
#endif
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_turnoff_reason(uint8_t *reason) {
	return hal_pmic_read(D1094XX_TURNOFF_REASON, reason);
}

int hal_pmic_irq_status(uint8_t status[2]) {
	int ret = hal_pmic_read(D1094XX_IRQ_STATUS_1, &status[0]);

	return ret < 0 ? ret : hal_pmic_read(D1094XX_IRQ_STATUS_2, &status[1]);
}

int hal_pmic_power_off(void) {
	return hal_pmic_update(D1094XX_POWER, D1094XX_POWER_POWEROFF, D1094XX_POWER_POWEROFF);
}

int hal_pmic_switch_off_supplies(void) {
	return hal_pmic_write(D1094XX_SUPPLY_ENABLE_1, hal_pmic_stock()->supplies_card_off);
}

int hal_pmic_start_values(uint8_t *before) {
	const struct fw89_board_pmic_stock *stock = hal_pmic_stock();
	int ret = 0;

	for (unsigned int i = 0; i < stock->start_count && ret == 0; i++)
		ret = hal_pmic_read(stock->start[i][0], &before[i]);
	return ret < 0 ? ret : hal_pmic_write_seq(stock->start, stock->start_count);
}

int hal_pmic_rf_supplies_on(void) {
	const struct fw89_board_pmic_stock *stock = hal_pmic_stock();
	const uint8_t seq[][2] = {
	        {D1094XX_SUPPLY_VOLTAGE_3, stock->rf_voltage[0]},
	        {D1094XX_SUPPLY_ENABLE_3, D1094XX_SUPPLY_ENABLE_3_VRF1_EN},
	        {D1094XX_SUPPLY_VOLTAGE_3, stock->rf_voltage[1]},
	        {D1094XX_SUPPLY_ENABLE_3, D1094XX_SUPPLY_ENABLE_3_VRF1_EN | D1094XX_SUPPLY_ENABLE_3_VRF2_EN},
	};

	return hal_pmic_write_seq(seq, sizeof(seq) / sizeof(seq[0]));
}

int hal_pmic_stock_boot_rest(uint8_t before[3]) {
	static const uint8_t rest[][2] = {
	        {D1094XX_SUPPLY_ENABLE_2, 0x09},
	        {0x0D, 0x00},
	        {D1094XX_POWER, 0x10},
	};
	int ret = 0;

	if (fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71))
		return -ENOTSUP;
	for (unsigned int i = 0; i < 3 && ret == 0; i++)
		ret = hal_pmic_read(rest[i][0], &before[i]);
	return ret < 0 ? ret : hal_pmic_write_seq(rest, 3);
}

int hal_pmic_irq_masks_init(void) {
	static const uint8_t masks[][2] = {
	        {D1094XX_IRQ_MASK_1, IRQ_MASK_1_START},
	        {D1094XX_IRQ_MASK_2, IRQ_MASK_2_START},
	};

	return hal_pmic_write_seq(masks, sizeof(masks) / sizeof(masks[0]));
}

int hal_pmic_charge_bit3_clear(void) {
	return hal_pmic_update(D1094XX_CHARGE_CONTROL, D1094XX_CHARGE_CONTROL_CHARGE_EN, 0);
}

/* The bits PASIC_SetChargeCurrent writes (charging.md facts 16, 48): the current, 4 and 7. */
#define CHARGE_CURRENT_BITS 0x93u

/*
 * The S75's and S68's form (charging.md fact 66): their PASIC_SetChargeCurrent computes the new
 * value from its shadow and writes the whole byte once, a plain write their transfer routine
 * allows (it has no refusal for 0x10, the EL71's has).
 */
int hal_pmic_charge_write(uint8_t value, uint8_t *now) {
#ifdef FW89_RAMBOOT
	(void)value;
	(void)now;
	return -EPERM; /* D38: RAM-boot images never write CHARGE_CONTROL */
#else
	if (!initialized)
		return -EINVAL;
	if (value & ~CHARGE_CURRENT_BITS)
		return -EINVAL;
	int ret;
	hal_mutex_lock(&lock);
	ret = write_locked(D1094XX_CHARGE_CONTROL, value);
	hal_mutex_unlock(&lock);
	if (ret == 0 && now)
		ret = hal_pmic_read(D1094XX_CHARGE_CONTROL, now);
	return ret;
#endif
}

int hal_pmic_charge_current(uint8_t clear, uint8_t set, uint8_t *now) {
#ifdef FW89_RAMBOOT
	(void)clear;
	(void)set;
	(void)now;
	return -EPERM; /* D38: RAM-boot images never write CHARGE_CONTROL */
#else
	if (((unsigned)clear | set) & ~CHARGE_CURRENT_BITS)
		return -EINVAL;
	/* As the stock: the clear, then the set (code 5's empty one included), each a
	   read-modify-write. */
	int ret = hal_pmic_update(D1094XX_CHARGE_CONTROL, clear, 0);
	if (ret == 0)
		ret = hal_pmic_update(D1094XX_CHARGE_CONTROL, set, set);
	if (ret == 0 && now)
		ret = hal_pmic_read(D1094XX_CHARGE_CONTROL, now);
	return ret;
#endif
}

bool hal_vibra_write(uint8_t code) {
	return code <= 84 && hal_pmic_write(D1094XX_VIBRA, code) == 0;
}

void hal_vibra_panic_off(void) {
	if (hal_i2c_write_reg_panic(FW89_BOARD_PMIC_I2C_ADDR, D1094XX_VIBRA, 0) < 0)
		(void)hal_i2c_write_reg_panic(FW89_BOARD_PMIC_I2C_ADDR, D1094XX_VIBRA, 0);
}

bool hal_vibra_init(void) {
	uint8_t supply;
	if (!hal_vibra_write(0) || hal_pmic_read(D1094XX_SUPPLY_ENABLE_2, &supply) < 0)
		return false;
	return (supply & 1) != 0;
}
