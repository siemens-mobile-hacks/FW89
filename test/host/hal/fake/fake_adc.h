/* SPDX-License-Identifier: MIT */
/* The ADC's registers for test_adc.c, on fake_adc.c's register file. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

void fake_adc_ready(bool ready);    /* ADC_STAT's READY */
void fake_adc_data(uint32_t value); /* ADC_DATA(0) */
/* Accesses outside the ADC's registers, which the file doesn't model. */
unsigned int fake_adc_strays(void);
