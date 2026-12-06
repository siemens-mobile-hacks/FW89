/* SPDX-License-Identifier: MIT */
/*
 * Display backlight through the D1094's light block. The register writes are the stock
 * firmware's on both phones (doc/hw/display.md, "Backlight"): LIGHT_CONTROL's LED2 output is
 * EXTBOOST_EN, which enables the boost converter for the LED anodes, and LIGHT_PWM1 sinks the
 * display backlight. The keypad light (LIGHT_PWM2) is left off.
 *
 * The boost converter also needs not both VSIM1CTRL and LED_FL_OFF high; FW89 drives LED_FL_OFF
 * low as a GPIO, where the stock firmware hands the pin to the TPU (T_OUT0) at level low.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/light.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#define PMIC FW89_BOARD_PMIC_I2C_ADDR

#define ENABLE_ALL \
	(D1094XX_LIGHT_ENABLE_LED1_EN | D1094XX_LIGHT_ENABLE_LED2_EN | D1094XX_LIGHT_ENABLE_LED3_EN)
#define ENABLE_ON (D1094XX_LIGHT_ENABLE_LED1_EN | D1094XX_LIGHT_ENABLE_LED3_EN)
#define CONTROL_IDLE                                                 \
	(D1094XX_LIGHT_CONTROL_LED1_EN | D1094XX_LIGHT_CONTROL_PWM1_EN | \
	        D1094XX_LIGHT_CONTROL_PWM2_EN | D1094XX_LIGHT_CONTROL_MASTER_EN)
#define CONTROL_BOOST (CONTROL_IDLE | D1094XX_LIGHT_CONTROL_LED2_EN)

static bool on;

static int write_all(const uint8_t (*regs)[2], size_t n) {
	for (size_t i = 0; i < n; i++) {
		int ret = hal_i2c_write_reg(PMIC, regs[i][0], regs[i][1]);

		if (ret < 0)
			return ret;
	}
	return 0;
}

int hal_light_init(void) {
	static const uint8_t regs[][2] = {
	        {D1094XX_LIGHT_ENABLE, ENABLE_ALL},
	        {D1094XX_LIGHT_PWM1, 0},
	        {D1094XX_LIGHT_PWM2, 0},
	        {D1094XX_LIGHT_CONTROL, CONTROL_IDLE},
	};
	int ret = hal_i2c_init();

	if (ret < 0)
		return ret;
	GPIO_PIN(FW89_GPIO_LED_FL_OFF) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW;
	on = false;
	return write_all(regs, sizeof(regs) / sizeof(regs[0]));
}

int hal_light_display(unsigned int pwm) {
	if (pwm > HAL_LIGHT_PWM_MAX)
		return -EINVAL;
	if (pwm == 0) {
		static const uint8_t regs[][2] = {
		        {D1094XX_LIGHT_PWM1, 0},
		        {D1094XX_LIGHT_CONTROL, CONTROL_IDLE},
		};
		on = false;
		return write_all(regs, sizeof(regs) / sizeof(regs[0]));
	}
	if (on)
		return hal_i2c_write_reg(PMIC, D1094XX_LIGHT_PWM1, (uint8_t)pwm);

	static const uint8_t boost_on[][2] = {
	        {D1094XX_LIGHT_ENABLE, ENABLE_ALL},
	        {D1094XX_LIGHT_CONTROL, CONTROL_BOOST},
	        {D1094XX_LIGHT_ENABLE, ENABLE_ON},
	};
	int ret = hal_i2c_write_reg(PMIC, D1094XX_LIGHT_PWM1, (uint8_t)pwm);
	if (ret == 0)
		ret = write_all(boost_on, sizeof(boost_on) / sizeof(boost_on[0]));
	on = ret == 0;
	return ret;
}
