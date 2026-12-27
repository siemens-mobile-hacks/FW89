/* SPDX-License-Identifier: MIT */
/*
 * hal/light: the PMIC light registers, the LED_FL_OFF boost gate and on the EL71 the flash and
 * slider LED switches (output low, doc/hw/board-el71.md fact 63) after init, on and off (on the
 * S75 without a W2182 holding the flash LED off: the boost refused, D46),
 * read back over I2C (the emulator keeps the registers but not the light itself,
 * doc/emu-gaps/2026-12-06-pmic-d1094xx.md). The registers and the pin are restored afterwards.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/light.h>
#include <hal/w2182.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#include "../tap.h"

#define PMIC FW89_BOARD_PMIC_I2C_ADDR
#if FW89_IMAGE_HAS_W2182
#define BOOST_REFUSED (!hal_w2182_flash_held_off())
#else
#define BOOST_REFUSED 0
#endif

static const uint8_t regs[] = {
        D1094XX_LIGHT_ENABLE, D1094XX_LIGHT_PWM1, D1094XX_LIGHT_PWM2, D1094XX_LIGHT_CONTROL};

static uint8_t rd(uint8_t reg) {
	uint8_t v = 0xEE;

	hal_i2c_read_reg(PMIC, reg, &v, 1);
	return v;
}

HALTEST_SUITE(light) {
	uint8_t saved[sizeof(regs)];
	uint32_t saved_pin = GPIO_PIN(FW89_GPIO_LED_FL_OFF);
#if FW89_IMAGE_HAS_EL71
	static const struct {
		const char *name;
		unsigned int pin;
	} rest[] = {{"LED_FL_EN", FW89_GPIO_LED_FL_EN}, {"LED_FL_TRIG", FW89_GPIO_LED_FL_TRIG},
	        {"LIGHT_PWM3 (slider LED)", FW89_GPIO_LIGHT_PWM3}};
	uint32_t saved_rest[3];

	for (unsigned int i = 0; i < 3; i++)
		saved_rest[i] = GPIO_PIN(rest[i].pin);
#endif

	hal_i2c_init();
	for (unsigned int i = 0; i < sizeof(regs); i++)
		saved[i] = rd(regs[i]);

	tap_eq_u32("hal_light_init", 0, (uint32_t)hal_light_init());
	tap_eq_u32("LED_FL_OFF: GPIO output low", GPIO_PS_MANUAL | GPIO_DIR_OUT,
	        GPIO_PIN(FW89_GPIO_LED_FL_OFF) & (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH));
	tap_eq_u32("idle LIGHT_CONTROL: boost off", 0x3A, rd(D1094XX_LIGHT_CONTROL));
	tap_eq_u32("idle LIGHT_PWM1", 0, rd(D1094XX_LIGHT_PWM1));
#if FW89_IMAGE_HAS_EL71
	for (unsigned int i = 0; i < 3; i++)
		tap_eq_u32(
		        rest[i].name, GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW, GPIO_PIN(rest[i].pin));
#endif

	if (BOOST_REFUSED) {
		/* D46: the boost needs the W2182 holding the flash LED off (the emulator has none). */
		tap_eq_u32("S75: boost refused", (uint32_t)-EPERM, (uint32_t)hal_light_display(0x40));
		tap_eq_u32("S75: LIGHT_PWM1 set", 0x40, rd(D1094XX_LIGHT_PWM1));
		tap_eq_u32("S75: LIGHT_CONTROL: boost off", 0x3A, rd(D1094XX_LIGHT_CONTROL));
		tap_eq_u32("S75: LIGHT_ENABLE unchanged", 0x07, rd(D1094XX_LIGHT_ENABLE));
		tap_eq_u32("S75: dim refused", (uint32_t)-EPERM, (uint32_t)hal_light_display(8));
		tap_eq_u32("S75: boost still off", 0x3A, rd(D1094XX_LIGHT_CONTROL));
	} else {
		tap_eq_u32("on at 0x40", 0, (uint32_t)hal_light_display(0x40));
		tap_eq_u32("LIGHT_PWM1", 0x40, rd(D1094XX_LIGHT_PWM1));
		tap_eq_u32("LIGHT_CONTROL: LED2 = EXTBOOST_EN on", 0x3E, rd(D1094XX_LIGHT_CONTROL));
		tap_eq_u32("LIGHT_ENABLE", 0x05, rd(D1094XX_LIGHT_ENABLE));
		tap_eq_u32("keypad light (PWM2) at the display's value", 0x40, rd(D1094XX_LIGHT_PWM2));

		tap_eq_u32("dim to 8", 0, (uint32_t)hal_light_display(8));
		tap_eq_u32("LIGHT_PWM1", 8, rd(D1094XX_LIGHT_PWM1));
		tap_eq_u32("keypad light (PWM2) dimmed too", 8, rd(D1094XX_LIGHT_PWM2));
		tap_eq_u32("boost still on", 0x3E, rd(D1094XX_LIGHT_CONTROL));
	}

	tap_eq_u32("off", 0, (uint32_t)hal_light_display(0));
	tap_eq_u32("LIGHT_PWM1", 0, rd(D1094XX_LIGHT_PWM1));
	tap_eq_u32("LIGHT_CONTROL: boost off", 0x3A, rd(D1094XX_LIGHT_CONTROL));
	tap_eq_u32("keypad light off", 0, rd(D1094XX_LIGHT_PWM2));
	tap_ok(hal_light_display(HAL_LIGHT_PWM_MAX + 1) < 0, "level above the PWM range refused");

	for (unsigned int i = 0; i < sizeof(regs); i++)
		hal_i2c_write_reg(PMIC, regs[i], saved[i]);
	GPIO_PIN(FW89_GPIO_LED_FL_OFF) = saved_pin;
#if FW89_IMAGE_HAS_EL71
	for (unsigned int i = 0; i < 3; i++)
		GPIO_PIN(rest[i].pin) = saved_rest[i];
#endif
}
