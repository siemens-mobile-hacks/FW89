/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* One normal-polarity M_1 sample. The S66 battery monitor is the sole ADC user. */
int hal_s66_battery_adc(uint16_t *code);
