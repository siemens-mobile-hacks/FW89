/* SPDX-License-Identifier: MIT */
/*
 * Single ADC conversions, in the order of the stock firmware's battery reading at start
 * (doc/hw/battery.md facts 1-4): module clock, band gap, ADC clock K = 4, L = 13, converter on,
 * then per conversion the channel with ENSTOP, a 40 us settling wait, START, READY, DATA0; once
 * normal and once inverted. The temperature sensor the same way, with the stock's channel 3
 * selection (doc/hw/battery.md facts 28-30).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/adc.h>
#include <hal/os.h>
#include <pmb887x.h>

#define SETTLE_US  40u
#define TIMEOUT_US 2000u
/* +M_0 -M_9 as the stock writes it (ADC_CTRL 0x4018 at A01DEEE4); the bsp header's
 * ADC_CTRL_MX_M0_M9_B is 0x12. */
#define MX_TEMPERATURE (0x18u | ADC_CTRL_TC_I_120)

static hal_mutex_t lock;
static bool initialized;
/* A thread's conversion is running: an interrupt handler's must not start (hal_adc_measure_irq). */
static volatile bool busy;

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

	/* The time comes before each look: a thread held off past the deadline looks once more. */
	uint64_t start = hal_time_us();
	for (;;) {
		bool past = hal_time_us() - start > TIMEOUT_US;

		if ((ADC_STAT & ADC_STAT_READY) != 0)
			break;
		if (past)
			return -ETIMEDOUT;
	}
	*out = (uint16_t)(ADC_DATA(0) & 0xFFF);
	return 0;
}

static int measure(uint32_t mx, uint16_t *normal, uint16_t *inverted) {
	int ret;

	if (!initialized)
		return -EINVAL;
	hal_mutex_lock(&lock);
	busy = true;
	ret = convert(mx, normal);
	if (ret == 0)
		ret = convert(mx | ADC_CTRL_INV, inverted);
	ADC_CTRL = ADC_CTRL_ADCON;
	busy = false;
	hal_mutex_unlock(&lock);
	return ret;
}

int hal_adc_measure_irq(unsigned int input, uint16_t *normal, uint16_t *inverted) {
	uint32_t mx;
	int ret = mx_of(input, &mx);
	if (ret < 0)
		return ret;
	if (!initialized)
		return -EINVAL;
	if (busy)
		return -EBUSY;
	ret = convert(mx, normal);
	if (ret == 0)
		ret = convert(mx | ADC_CTRL_INV, inverted);
	ADC_CTRL = ADC_CTRL_ADCON;
	return ret;
}

int hal_adc_measure(unsigned int input, uint16_t *normal, uint16_t *inverted) {
	uint32_t mx;
	int ret = mx_of(input, &mx);

	return ret < 0 ? ret : measure(mx, normal, inverted);
}

int hal_adc_measure_temperature(uint16_t *normal, uint16_t *inverted) {
	return measure(MX_TEMPERATURE, normal, inverted);
}
