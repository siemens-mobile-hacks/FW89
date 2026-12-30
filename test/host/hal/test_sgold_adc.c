/* SPDX-License-Identifier: MIT */
#define FW89_REGS_PMB8875
#include <errno.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/os.h>
#include <hal/sgold_adc.h>
#include <hal/stm.h>
#include <pmb887x.h>

#include "../lib/check.h"
#include "fake/fake_adc.h"

const struct fw89_board *fw89_board(void) {
	static const struct fw89_board board = {.eelite = 1};
	return &board;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

void hal_udelay(uint32_t us) {
	(void)us;
	CHECK(ADC_ANA_CTRL & ADC_ANA_CTRL_BG_PWUP);
}

uint32_t hal_stm_us(void) {
	static uint32_t now;
	return now += 100;
}

int main(void) {
	uint16_t code = 0, inverted = 0;
	ADC_ANA_CTRL = ADC_ANA_CTRL_TX_DIS;
	fake_adc_data(0x1234);
	CHECK_INT(hal_s66_battery_adc(&code), 0);
	CHECK_INT(code, 0x234);
	CHECK_INT(ADC_CTRL, 0);
	CHECK_INT(ADC_ANA_CTRL, ADC_ANA_CTRL_TX_DIS);

	ADC_ANA_CTRL = ADC_ANA_CTRL_TX_DIS;
	ADC_STAT = ADC_STAT_BUSY;
	CHECK_INT(hal_s66_battery_adc(&code), -ETIMEDOUT);
	CHECK_INT(ADC_CTRL, 0);
	CHECK_INT(ADC_ANA_CTRL, ADC_ANA_CTRL_TX_DIS);

	ADC_STAT = 0;
	ADC_ANA_CTRL = ADC_ANA_CTRL_TX_DIS | ADC_ANA_CTRL_BG_PWUP;
	CHECK_INT(hal_adc_measure_irq(1, &code, &inverted), 0);
	CHECK_INT(ADC_CTRL, 0);
	CHECK_INT(ADC_ANA_CTRL, ADC_ANA_CTRL_TX_DIS | ADC_ANA_CTRL_BG_PWUP);
	CHECK_INT(fake_adc_strays(), 0);
	return check_result("test_sgold_adc");
}
