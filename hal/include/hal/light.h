/* SPDX-License-Identifier: MIT */
/*
 * The display backlight: the D1094 PMIC's light block on I2C (LIGHT_PWM1 sinks LIGHT_DISP) and
 * the boost converter that feeds the LED anodes (doc/hw/display.md, "Backlight").
 */
#pragma once

#include <stdbool.h>

/* LIGHT_PWM1 runs from 0 to this. */
#define HAL_LIGHT_PWM_MAX 80u

/*
 * VBOOST off with the stock's off values (LIGHT_CONTROL = 0x3A for PMIC types 2 and 3, the
 * type's own value otherwise, doc/hw/pmic.md fact 28; PWM1 = PWM2 = 0; doc/hw/display.md
 * fact 35), then LIGHT_CONTROL read back. 0 only if EXTBOOST_EN (LED2) reads clear; -EIO if it
 * doesn't, or the I2C error. FW89 may start from a running stock with the backlight lit (the
 * memory card boot), so this comes before anything that could light an LED on VBOOST: on the S75
 * before W2182 reset (hal/w2182), on all boards first in hal_light_init().
 */
int hal_light_boost_off(void);

/*
 * hal_light_boost_off(), then the boost gate (LED_FL_OFF low) and the light block in its stock
 * idle state, backlight off. Returns 0 or a negative errno.
 */
int hal_light_init(void);

/*
 * pwm 1..HAL_LIGHT_PWM_MAX: on at that level, boost enabled; 0: off. On the S75 the boost also
 * feeds the flash LED (doc/hw/board-s75.md facts 45-47): unless hal_w2182_boost_safe(), only
 * the level is written and -EPERM returned, so the backlight stays dark (D46). While lit, a new
 * level writes only LIGHT_PWM1 and LIGHT_PWM2; after "off" or any failed write the next call writes
 * the whole stock on sequence (doc/hw/display.md fact 34), which waits 9 or 18 ms for the boost.
 */
int hal_light_display(unsigned int pwm);
/* The same with a keypad level of its own; display 0 stops both PWM sinks and preserves a lit torch. */
int hal_light_levels(unsigned int display, unsigned int keypad);

/*
 * Whether the keypad light has its level (from the start) or stays off, as the stock
 * keeps it under a closed slider (doc/hw/backlight.md fact 12). Changes a lit light at once.
 */
int hal_light_keypad(bool follow);

/* With the display bus idle and reserved on S75. The flash trigger stays low. */
int hal_light_torch(bool enable);
bool hal_light_torch_on(void);
void hal_light_crash_off(void);
