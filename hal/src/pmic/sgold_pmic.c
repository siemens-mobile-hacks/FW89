/* SPDX-License-Identifier: MIT */
/*
 * The D1094's charger registers on the SGOLD phones that charge (board charge_enabled), for
 * platform/power/charger.c: hal/pmic.h's charger calls over the S66's polled transfer
 * (hal_sgold_pmic_charger), since the generic I2C read fails there (doc/hw/pmic-stock-writes.md).
 * PM_CHARGE_UC and the interrupt are hal/src/pmic/pmic_charger.c's. doc/hw/sgold-s66-charging.md.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/sgold.h>

#define IDENTIFICATION 0x00
#define IRQ_STATUS_1   0x01
#define IRQ_STATUS_2   0x02
#define IRQ_MASK_1     0x03
#define IRQ_MASK_2     0x04
#define CHARGE_CONTROL 0x10
#define CHARGE_EN      0x08
#define CHARGE_BITS    0x93u

static uint8_t id;

static int reg_read(uint8_t reg, uint8_t *value) {
	*value = 0;
	return hal_sgold_pmic_charger(reg, value, true) ? 0 : -EIO;
}

static int reg_write(uint8_t reg, uint8_t value) {
	return hal_sgold_pmic_charger(reg, &value, false) ? 0 : -EIO;
}

int hal_pmic_init(void) {
	if (!fw89_board()->charge_enabled)
		return -ENODEV;
	if (id)
		return 0;
	uint8_t v;
	int ret = reg_read(IDENTIFICATION, &v);
	if (ret < 0)
		return ret;
	/* A D1094 of type 0, the only one any SGOLD stock was seen with (doc/hw/pmic.md fact 16). */
	if ((v & 0x87) != 0x84)
		return -ENODEV;
	id = v;
	return 0;
}

uint8_t hal_pmic_id(void) {
	return id;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	return hal_sgold_pmic_read(reg, value) ? 0 : -EIO;
}

/* Once in a run, as the stock's: pmic_init() and the charger both ask. */
int hal_pmic_irq_masks_init(void) {
	static bool written;

	if (written)
		return 0;
	int ret = reg_write(IRQ_MASK_1, 0x0a);
	if (ret == 0)
		ret = reg_write(IRQ_MASK_2, 0x40);
	written = ret == 0;
	return ret;
}

int hal_pmic_irq_status(uint8_t status[2]) {
	int ret = reg_read(IRQ_STATUS_1, &status[0]);
	return ret < 0 ? ret : reg_read(IRQ_STATUS_2, &status[1]);
}

/* The stock writes its shadow without bit 3 (PASIC_SetChargeEnabled, A10078FC); FW89 reads the
   register for it and writes the rest back only when bit 3 is set. */
int hal_pmic_charge_bit3_clear(void) {
	uint8_t v;
	int ret = reg_read(CHARGE_CONTROL, &v);
	if (ret < 0 || !(v & CHARGE_EN))
		return ret;
	return reg_write(CHARGE_CONTROL, (uint8_t)(v & ~CHARGE_EN));
}

int hal_pmic_charge_write(uint8_t value, uint8_t *now) {
	if (value & ~CHARGE_BITS)
		return -EINVAL;
	int ret = reg_write(CHARGE_CONTROL, value);
	if (ret == 0 && now)
		ret = reg_read(CHARGE_CONTROL, now);
	return ret;
}

/* The S66's PASIC_SetChargeCurrent writes the value once (A1007998): board charge_single_write. */
int hal_pmic_charge_current(uint8_t clear, uint8_t set, uint8_t *now) {
	(void)clear;
	(void)set;
	(void)now;
	return -EPERM;
}
