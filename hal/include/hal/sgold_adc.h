/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

/* One normal-polarity M_1 sample, as the charging tick's hal_adc_measure_irq(1, ...) takes it. */
int hal_s66_battery_adc(uint16_t *code);
/* The board temperature as the stock's AMC channel 3 (ADC_CTRL 0x4018, then 0x4058 inverted;
 * doc/hw/sgold-s66-charging.md). */
int hal_s66_temperature_adc(uint16_t *normal, uint16_t *inverted);
