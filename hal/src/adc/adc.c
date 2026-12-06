/* SPDX-License-Identifier: MIT */
/*
 * Single ADC conversions, in the order of the stock firmware's battery reading at start
 * (doc/hw/battery.md facts 1-4): module clock, band gap, ADC clock K = 4, L = 13, converter on,
 * then per conversion the channel with ENSTOP, a 40 us settling wait, START, READY, DATA0; once
 * normal and once inverted.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/adc.h>
#include <hal/os.h>
#include <pmb887x.h>

#define SETTLE_US  40u
#define TIMEOUT_US 2000u

static hal_mutex_t lock;
static bool initialized;

int hal_adc_init(void) {
	if (initialized)
		return 0;
	hal_mutex_init(&lock);
	ADC_CLC &= ~MOD_CLC_DISR;
	ADC_CLC = (ADC_CLC & ~MOD_CLC_RMC) | (1u << MOD_CLC_RMC_SHIFT);
	ADC_CLC |= MOD_CLC_EDIS;
	ADC_ANA_CTRL |= ADC_ANA_CTRL_BG_PWUP;
	ADC_CLK = (4u << ADC_CLK_K_SHIFT) | (13u << ADC_CLK_L_SHIFT);
	ADC_CTRL = ADC_CTRL_ADCON;
	initialized = true;
	return 0;
}

static int mx_of(unsigned int input, uint32_t *mx) {
	static const uint8_t codes[] = {
	        [0] = ADC_CTRL_MX_M0,
	        [1] = ADC_CTRL_MX_M1,
	        [2] = ADC_CTRL_MX_M2,
	        [7] = ADC_CTRL_MX_M7,
	        [8] = ADC_CTRL_MX_M8,
	        [9] = ADC_CTRL_MX_M9,
	        [10] = ADC_CTRL_MX_M10,
	};

	if (input >= sizeof(codes) || codes[input] == 0)
		return -EINVAL;
	*mx = codes[input];
	return 0;
}

static int convert(uint32_t ctrl, uint16_t *out) {
	ADC_CTRL = ADC_CTRL_ADCON | ADC_CTRL_ENSTOP | ctrl;
	hal_udelay(SETTLE_US);
	ADC_CTRL |= ADC_CTRL_START;

	uint64_t start = hal_time_us();
	while ((ADC_STAT & ADC_STAT_READY) == 0) {
		if (hal_time_us() - start > TIMEOUT_US)
			return -ETIMEDOUT;
	}
	*out = (uint16_t)(ADC_DATA(0) & 0xFFF);
	return 0;
}

int hal_adc_measure(unsigned int input, uint16_t *normal, uint16_t *inverted) {
	uint32_t mx;
	int ret = mx_of(input, &mx);

	if (ret < 0)
		return ret;
	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	ret = convert(mx, normal);
	if (ret == 0)
		ret = convert(mx | ADC_CTRL_INV, inverted);
	ADC_CTRL = ADC_CTRL_ADCON;
	hal_mutex_unlock(&lock);
	return ret;
}
