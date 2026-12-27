/* SPDX-License-Identifier: MIT */
/* The ADC's zero offset, on both families (doc/hw/battery.md facts 11, 30;
 * doc/hw/sgold-s66-charging.md facts 18-20). Pure. */
#pragma once

#include <stdint.h>

#define ADC_MID          0x800
#define ADC_OFFSET_LIMIT 30 /* the stocks subtract no more than this either way */

static inline int adc_offset_clamp(int offset) {
	if (offset > ADC_OFFSET_LIMIT)
		return ADC_OFFSET_LIMIT;
	return offset < -ADC_OFFSET_LIMIT ? -ADC_OFFSET_LIMIT : offset;
}

/* A normal and an inverted conversion are mirror images around the middle code, apart from it. */
static inline int adc_offset(uint32_t normal, uint32_t inverted) {
	return (int)(normal + inverted) / 2 - ADC_MID;
}
