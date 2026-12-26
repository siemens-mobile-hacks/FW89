/* SPDX-License-Identifier: MIT */
/*
 * The battery under layer 1's transmit bursts (doc/hw/charging.md fact 78): the lowest of the
 * conversions taken in the bursts themselves, at the strobe their windows give (hal/tpu.h).
 */
#pragma once

#include <stdint.h>

/* Every HAL_ADC_BURST_EVERY-th normal burst converts input M_<input>: 18 a second in a call. After
   hal_adc_init(). 0 or a negative errno. */
#define HAL_ADC_BURST_EVERY 12u
int hal_adc_burst_start(unsigned int input);
/* The conversions since the last call: their number, and the pair of the lowest (untouched when 0). */
unsigned int hal_adc_burst_take(uint16_t *normal, uint16_t *inverted);
