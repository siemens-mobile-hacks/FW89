/* SPDX-License-Identifier: MIT */
/*
 * The D1094's registers on the SGOLD phones, for hal/src/pmic/pmic_common.c, platform/pmic and
 * platform/power/charger.c, over the S66's polled transfer, since the generic I2C read fails there
 * (doc/hw/pmic-stock-writes.md). Writes are limited to the charger's (hal_sgold_pmic_charger).
 * PM_CHARGE_UC and the interrupt are hal/src/pmic/pmic_charger.c's. doc/hw/sgold-s66-charging.md.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/sgold.h>

#define IDENTIFICATION 0x00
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

int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n) {
	int ret = 0;

	for (size_t i = 0; i < n && ret == 0; i++)
		ret = reg_write(regs[i][0], regs[i][1]);
	return ret;
}

static bool known;

int hal_pmic_first_contact(struct hal_pmic_first *first) {
	known = hal_sgold_pmic_start(&first->id, &first->turnoff, &first->turnoff_read);
	/* Type 0 is the only one any SGOLD stock was seen with (doc/hw/pmic.md fact 16). */
	first->type = known ? 0 : HAL_PMIC_TYPE_UNKNOWN;
	return first->id || first->turnoff_read ? 0 : -EIO;
}

int hal_pmic_start_status(uint8_t status[2]) {
	if (!known)
		return -ENODEV;
	int ret = hal_pmic_irq_masks_init();
	return ret < 0 ? ret : hal_pmic_irq_status(status);
}

int hal_pmic_start_values(const uint8_t (**regs)[2], uint8_t *before) {
	(void)regs;
	(void)before;
	return 0;
}

int hal_pmic_usb_boot(void) {
	return -ENOTSUP;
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
