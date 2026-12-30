/* SPDX-License-Identifier: MIT */
/* Single-shot conversions of every SGOLD phone: the battery (M_1) and the board temperature (the
 * stock's AMC channel 3). See doc/hw/sgold-s66-power.md and doc/hw/sgold-s66-charging.md. */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <stdbool.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/adc.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/sgold_adc.h>
#include <hal/stm.h>

/* The stock's ADC channel table (S66v34 A15A7258): channel 3 normal and inverted. */
#define TEMPERATURE     0x4018u
#define TEMPERATURE_INV 0x4058u

static bool supported(void) {
	return hal_sgold_measures();
}

static int convert(uint32_t ctrl, uint16_t *code) {
	ADC_CLC &= ~MOD_CLC_DISR;
	ADC_CLC |= MOD_CLC_SPEN | MOD_CLC_SBWE | (1u << MOD_CLC_RMC_SHIFT);
	ADC_CLK = (4u << ADC_CLK_K_SHIFT) | (13u << ADC_CLK_L_SHIFT);
	uint32_t analog = ADC_ANA_CTRL;
	ADC_ANA_CTRL = analog | ADC_ANA_CTRL_BG_PWUP;
	ADC_CTRL = ADC_CTRL_ADCON;
	hal_udelay(150);
	ADC_CTRL = ADC_CTRL_ADCON | ctrl;
	hal_udelay(40);
	ADC_CTRL |= ADC_CTRL_START;
	uint32_t start = hal_stm_us();
	int ret = 0;
	while (ADC_STAT & ADC_STAT_BUSY) {
		if (hal_stm_us() - start >= 2000) {
			ret = -ETIMEDOUT;
			break;
		}
	}
	if (ret == 0)
		*code = (uint16_t)(ADC_DATA(0) & 0xfff);
	ADC_CTRL = 0;
	if (!(analog & ADC_ANA_CTRL_BG_PWUP))
		ADC_ANA_CTRL &= ~ADC_ANA_CTRL_BG_PWUP;
	return ret;
}

/* A thread's conversion (about 200 us) with interrupts off: neither another thread nor the
   charging tick's interrupt (hal_adc_measure_irq) can reconfigure the ADC in its middle. */
static int locked(uint32_t ctrl, uint16_t *code) {
	hal_irqstate_t s = hal_irq_save();
	int ret = convert(ctrl, code);
	hal_irq_restore(s);
	return ret;
}

int hal_s66_battery_adc(uint16_t *code) {
	if (!supported())
		return -ENODEV;
	return locked(ADC_CTRL_BUFSIZE_7 | ADC_CTRL_MX_M1, code);
}

int hal_s66_temperature_adc(uint16_t *normal, uint16_t *inverted) {
	if (!supported())
		return -ENODEV;
	/* As the stock converts them (and the battery): BUFSIZE 7, one conversion. */
	int ret = locked(ADC_CTRL_BUFSIZE_7 | TEMPERATURE, normal);
	return ret < 0 ? ret : locked(ADC_CTRL_BUFSIZE_7 | TEMPERATURE_INV, inverted);
}

/* The charging tick's conversion (hal/charge_tick.h): the battery only, as the thread's reading. */
int hal_adc_measure_irq(unsigned int input, uint16_t *normal, uint16_t *inverted) {
	if (!supported() || input != 1)
		return -EINVAL;
	*inverted = 0;
	return convert(ADC_CTRL_BUFSIZE_7 | ADC_CTRL_MX_M1, normal);
}
