/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD2 measurement ADC (the stock firmware's "AMC"), single conversions only, set up as the
 * stock firmware does for its battery reading at start (doc/hw/battery.md). The GSM layer's
 * triggered conversions are not used.
 */
#pragma once

#include <stdint.h>

/* 12-bit results; the input is centred on this code. */
#define HAL_ADC_MID 0x800u

/* Clock, band gap and converter on. Safe to call more than once. */
int hal_adc_init(void);

/*
 * Converts analog input M_<input> (the board's channel number: 0, 1, 2, 7, 8, 9, 10) once
 * normally and once with the pre-amplifier input inverted. Returns 0, -EINVAL for an input the
 * ADC can't select, or -ETIMEDOUT.
 */
int hal_adc_measure(unsigned int input, uint16_t *normal, uint16_t *inverted);
