/* SPDX-License-Identifier: MIT */
/* PWM per brightness level, 0 = off, on the D1094's sinks of every phone: the stocks' scale is
 * 0x50 for 100 % (doc/hw/backlight.md fact 10); the top level is their start-up 0x40, the dim
 * level their 10 % step. */
#pragma once

#include <stdint.h>
#include <platform/display.h>

static const uint8_t backlight_pwm[DISPLAY_BACKLIGHT_LEVELS + 1] = {
        0, DISPLAY_DIM_PWM, 16, 28, 40, 64};
