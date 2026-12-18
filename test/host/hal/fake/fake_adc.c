/* SPDX-License-Identifier: MIT */
#include <pmb887x.h>

#include "fake_adc.h"

static uint32_t adc[0x100 / 4];
static uint32_t stray_cell;
static unsigned int strays;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr >= ADC_BASE && addr < ADC_BASE + sizeof(adc))
		return &adc[(addr - ADC_BASE) / 4];
	strays++;
	return &stray_cell;
}

unsigned int fake_adc_strays(void) {
	return strays;
}

void fake_adc_ready(bool ready) {
	ADC_STAT = ready ? ADC_STAT_READY : 0;
}

void fake_adc_data(uint32_t value) {
	ADC_DATA(0) = value;
}
