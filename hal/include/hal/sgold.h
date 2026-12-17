/* SPDX-License-Identifier: MIT */
/* S66 diagnostic display. See doc/hw/sgold-s66-peripherals.md. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

bool hal_sgold_display_init(void);
bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride);
bool hal_sgold_light(bool on);
/* Both sinks at pwm, 1..HAL_SGOLD_LIGHT_PWM_MAX (the stocks' 100 %), 0: off. While lit, a new
 * level writes only the two sinks, as the stocks' fade does (doc/hw/backlight.md fact 10). */
#define HAL_SGOLD_LIGHT_PWM_MAX 0x50u
bool hal_sgold_light_pwm(unsigned pwm);
#ifdef FW89_S66_RAM_LIGHT
bool hal_s66_light_armed(void);
#endif
#ifdef FW89_S66_PULSE
bool hal_s66_light_pulse(void);
#endif
/* S66 only. Returns whether the identified PMIC accepted the three-byte request. */
bool hal_s66_power_off(void);

/* SK65 diagnostic keyboard expander, doc/hw/sgold-sk65.md. */
bool hal_sk65_init(void);
bool hal_sk65_read(uint8_t events[16]);
bool hal_sk65_ru(void);

/* S66 D1094xx mono path only, doc/hw/pmic-stock-writes.md. */
bool hal_s66_speaker(bool on);
