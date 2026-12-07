/* SPDX-License-Identifier: MIT */
/*
 * The display backlight: the D1094 PMIC's light block on I2C (LIGHT_PWM1 sinks LIGHT_DISP) and
 * the boost converter that feeds the LED anodes (doc/hw/display.md, "Backlight").
 */
#pragma once

/* LIGHT_PWM1 runs from 0 to this. */
#define HAL_LIGHT_PWM_MAX 80u

/*
 * I2C, the boost gate (LED_FL_OFF low) and the light block in its stock idle state, backlight
 * off. Returns 0 or a negative errno.
 */
int hal_light_init(void);

/*
 * pwm 1..HAL_LIGHT_PWM_MAX: on at that level, boost enabled; 0: off. On the S75 the boost also
 * feeds the flash LED (doc/hw/board-s75.md facts 45-47): unless hal_w2182_flash_held_off(), only
 * the level is written and -EPERM returned, so the backlight stays dark (D46).
 */
int hal_light_display(unsigned int pwm);
