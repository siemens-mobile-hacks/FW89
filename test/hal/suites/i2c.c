/* SPDX-License-Identifier: MIT */
/*
 * hal/i2c against the D1094 PMIC: register reads, a write read back (LIGHT_PWM2, restored
 * afterwards), a NACK from an address nobody answers, and that the bus works after it.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#include "../tap.h"

#define PMIC   FW89_BOARD_PMIC_I2C_ADDR
#define NOBODY 0x50

HALTEST_SUITE(i2c) {
	uint8_t id = 0, saved = 0, v = 0;

	tap_eq_u32("hal_i2c_init", 0, (uint32_t)hal_i2c_init());
	tap_eq_u32("ADDRCFG: master, stop on NACK and arbitration loss",
	        I2C_ADDRCFG_MnS | I2C_ADDRCFG_SONA | I2C_ADDRCFG_SOPE, I2C_ADDRCFG);
	tap_eq_u32("hal_i2c_init again", 0, (uint32_t)hal_i2c_init());

	tap_eq_u32("PMIC identification read", 0,
	        (uint32_t)hal_i2c_read_reg(PMIC, D1094XX_IDENTIFICATION, &id, 1));
	tap_diag("PMIC identification 0x%02x", id);
	tap_ok(id != 0x00 && id != 0xFF, "PMIC identification is neither 0x00 nor 0xFF");

	tap_eq_u32(
	        "read LIGHT_PWM2", 0, (uint32_t)hal_i2c_read_reg(PMIC, D1094XX_LIGHT_PWM2, &saved, 1));
	tap_eq_u32("write LIGHT_PWM2", 0, (uint32_t)hal_i2c_write_reg(PMIC, D1094XX_LIGHT_PWM2, 0x2A));
	hal_i2c_read_reg(PMIC, D1094XX_LIGHT_PWM2, &v, 1);
	tap_eq_u32("LIGHT_PWM2 reads back", 0x2A, v);
	const uint8_t raw[2] = {D1094XX_LIGHT_PWM2, saved};
	tap_eq_u32("plain write (register, value)", 0, (uint32_t)hal_i2c_write(PMIC, raw, 2));
	hal_i2c_read_reg(PMIC, D1094XX_LIGHT_PWM2, &v, 1);
	tap_eq_u32("LIGHT_PWM2 restored", saved, v);

	tap_eq_u32("read from an absent device", (uint32_t)-EIO,
	        (uint32_t)hal_i2c_read_reg(NOBODY, 0, &v, 1));
	tap_eq_u32(
	        "write to an absent device", (uint32_t)-EIO, (uint32_t)hal_i2c_write_reg(NOBODY, 0, 0));
	v = 0;
	tap_eq_u32("PMIC answers after the NACKs", 0,
	        (uint32_t)hal_i2c_read_reg(PMIC, D1094XX_IDENTIFICATION, &v, 1));
	tap_eq_u32("same identification", id, v);
}
