/* SPDX-License-Identifier: MIT */
/*
 * hal/adc: the stock set-up, the battery input's two conversions against the board's divider and
 * emulated voltage (boards/<board>.toml via the bsp: within 2 %), and an input the ADC can't
 * select.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/adc.h>
#include <pmb887x.h>

#include "../tap.h"

/* The pre-amplifier's nominal gain on M_1 (doc/hw/battery.md fact 6), percent. */
#define GAIN 44

static const struct fw89_board_adc *battery(void) {
	for (size_t i = 0; i < fw89_board()->adc_count; i++)
		if (fw89_board()->adc[i].channel == fw89_board()->adc_battery)
			return &fw89_board()->adc[i];
	return NULL;
}

HALTEST_SUITE(adc) {
	uint16_t normal = 0, inverted = 0;

	tap_eq_u32("hal_adc_init", 0, (uint32_t)hal_adc_init());
	tap_eq_u32("ADC clock K = 4, L = 13 (as the stock firmware)", 0x0D04, ADC_CLK & 0xFFFF);
	tap_ok((ADC_ANA_CTRL & ADC_ANA_CTRL_BG_PWUP) != 0, "band gap on");

	tap_eq_u32("measure M_1", 0,
	        (uint32_t)hal_adc_measure(fw89_board()->adc_battery, &normal, &inverted));
	tap_diag("M_1 normal 0x%03x inverted 0x%03x", normal, inverted);
	tap_in_range("normal and inverted mirror each other", normal + inverted, 4094, 4097);

	const struct fw89_board_adc *in = battery();
	if (in == NULL || in->type != FW89_ADC_DIVIDER) {
		tap_skip("battery code matches the board's voltage", "no divider in board.h");
	} else {
		uint32_t mv = in->value * in->r2 / (in->r1 + in->r2) * GAIN / 100;
		uint32_t code = (mv + 1000) * 4095 / 2000;
		uint32_t tol = (code - HAL_ADC_MID) / 50;
		tap_diag("expected 0x%03x for %u mV at the input", (unsigned)code, (unsigned)in->value);
		tap_in_range(
		        "battery code matches the board's voltage (2 %)", normal, code - tol, code + tol);
	}
	tap_eq_u32("M_3 doesn't exist", (uint32_t)-EINVAL,
	        (uint32_t)hal_adc_measure(3, &normal, &inverted));

	tap_eq_u32("measure the temperature sensor (+M_0 -M_9, 120 uA)", 0,
	        (uint32_t)hal_adc_measure_temperature(&normal, &inverted));
	tap_diag("temperature normal 0x%03x inverted 0x%03x", normal, inverted);
	tap_in_range("temperature: normal and inverted mirror each other", normal + inverted, 4094, 4097);
	tap_ok(normal != HAL_ADC_MID, "temperature: the current source drives the input");
	tap_eq_u32("converter left on, current source off", ADC_CTRL_ADCON, ADC_CTRL);
}
