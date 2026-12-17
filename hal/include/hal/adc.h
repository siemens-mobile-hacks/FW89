/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD2 measurement ADC (the stock firmware's "AMC"), single conversions only, set up as the
 * stock firmware does for its battery and temperature readings at start (doc/hw/battery.md). The
 * GSM layer's triggered conversions are not used. One conversion pair at a time: the battery and
 * the temperature never measure together.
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

/*
 * The same from an interrupt handler (the charging tick, hal/charge_tick.h): -EBUSY while a
 * thread's conversion runs, instead of waiting for it.
 */
int hal_adc_measure_irq(unsigned int input, uint16_t *normal, uint16_t *inverted);

/*
 * Converts the board's temperature sensor as the stock reads its AMC channel 3 (doc/hw/battery.md
 * facts 28-30): +M_0 (the NTC beside the VCXO) against -M_9 (the 15 k reference) with the 120 uA
 * current source, once normally and once inverted. Returns 0, -EINVAL before hal_adc_init(), or
 * -ETIMEDOUT.
 */
int hal_adc_measure_temperature(uint16_t *normal, uint16_t *inverted);
