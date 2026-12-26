/* SPDX-License-Identifier: MIT */
/* hal/adc_burst.h, in the strobe's interrupt. */
#include <stdbool.h>
#include <stddef.h>

#include <hal/adc.h>
#include <hal/adc_burst.h>
#include <hal/os.h>
#include <hal/tpu.h>

static struct {
	unsigned int input, skip, n;
	uint16_t normal, inverted;
} low;

static void on_strobe(int irq, void *arg) {
	uint16_t normal, inverted;

	(void)irq;
	(void)arg;
	if (low.skip) {
		low.skip--;
		return;
	}
	/* Late, after the burst: this conversion would miss it, the next burst's may not. */
	if (!hal_tpu_transmitting() || hal_adc_measure_irq(low.input, &normal, &inverted) != 0)
		return;
	low.skip = HAL_ADC_BURST_EVERY - 1u;
	if (low.n == 0 || normal - inverted < low.normal - low.inverted) {
		low.normal = normal;
		low.inverted = inverted;
	}
	low.n++;
}

int hal_adc_burst_start(unsigned int input) {
	low.input = input;
	return hal_tpu_burst_irq_attach(on_strobe);
}

unsigned int hal_adc_burst_take(uint16_t *normal, uint16_t *inverted) {
	hal_irqstate_t s = hal_irq_save();
	unsigned int n = low.n;

	if (n) {
		*normal = low.normal;
		*inverted = low.inverted;
	}
	low.n = 0;
	hal_irq_restore(s);
	return n;
}
