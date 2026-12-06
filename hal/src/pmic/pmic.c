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
#include <hal/pmic.h>
#include <peripheral/pmic/D1094XX.h>

#define PMIC FW89_BOARD_PMIC_I2C_ADDR

static hal_mutex_t lock;
static bool initialized;
static uint8_t id;

int hal_pmic_init(void) {
	if (initialized)
		return 0;

	int ret = hal_i2c_init();
	if (ret < 0)
		return ret;
	hal_mutex_init(&lock);
	initialized = true;
	ret = hal_i2c_read_reg(PMIC, D1094XX_IDENTIFICATION, &id, 1);
	if (ret < 0)
		id = 0;
	return ret;
}

uint8_t hal_pmic_id(void) {
	return id;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	int ret = hal_i2c_read_reg(PMIC, reg, value, 1);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	int ret = hal_i2c_write_reg(PMIC, reg, value);
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_update(uint8_t reg, uint8_t mask, uint8_t bits) {
	uint8_t v;

	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	int ret = hal_i2c_read_reg(PMIC, reg, &v, 1);
	if (ret == 0)
		ret = hal_i2c_write_reg(PMIC, reg, (uint8_t)((v & ~mask) | (bits & mask)));
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n) {
	int ret = 0;

	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	for (size_t i = 0; i < n && ret == 0; i++)
		ret = hal_i2c_write_reg(PMIC, regs[i][0], regs[i][1]);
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
