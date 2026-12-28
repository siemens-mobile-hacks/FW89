/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rf.h>

static bool enabled;
static int failure;
static uint32_t pa;

void hal_gpio_config(unsigned int pin, uint32_t config) {
	if (pin == 47 && fw89_board_is(FW89_PHONE_S68))
		pa = config;
	if (pin == FW89_GPIO_PM_RF2_EN)
		enabled = (config & HAL_GPIO_HIGH) != 0;
}

void hal_gpio_write(unsigned int pin, bool high) {
	assert(pin == FW89_GPIO_PM_RF2_EN);
	enabled = high;
}

int hal_pmic_init(void) {
	assert(enabled);
	return failure == 1 ? -EIO : 0;
}

int hal_pmic_rf_supplies_on(void) {
	assert(enabled && failure != 1);
	return failure == 2 ? -EIO : 0;
}

void hal_udelay(uint32_t us) {
	assert(us == 1000);
}

int main(void) {
	bool s68 = fw89_board_is(FW89_PHONE_S68);
	if (s68) {
		assert(hal_rf_transmit(HAL_RF_GSM850, 128) == 0);
		assert(hal_rf_transmit(HAL_RF_PCS1900, 512) != 0);
		assert(hal_rf_receive(HAL_RF_DCS1800, 512, 3) == hal_rf_receive(HAL_RF_DCS1800, 512, 0));
	}
	for (int i = 0; i < 2; i++) {
		assert(hal_rf_board_init() == 0 && enabled);
		assert(!s68 || pa == HAL_GPIO_OUT_ALT(0));
		hal_rf_board_stop();
		assert(!enabled);
		assert(!s68 || pa == (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT));
	}
	for (failure = 1; failure <= 2; failure++) {
		pa = 0;
		assert(hal_rf_board_init() == -EIO && !enabled);
		assert(!s68 || pa == (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT));
	}
	failure = 0;
	/* The E71 stock's Bright driver leaves PM_RF2_EN high (gsm-l1-rf-bright6pla.md fact 13). */
	hal_rf_select(HAL_RF_BRIGHT6PLA, 31);
	assert(hal_rf_board_init() == 0 && enabled);
	hal_rf_board_stop();
	assert(enabled);
	hal_rf_select(HAL_RF_HD155153NP, 0);
	hal_rf_board_stop();
	assert(!enabled);
	return 0;
}
