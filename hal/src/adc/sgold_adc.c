/* SPDX-License-Identifier: MIT */
/* S66 single-shot battery input. See doc/hw/sgold-s66-power.md. */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/os.h>
#include <hal/sgold_adc.h>
#include <hal/stm.h>

int hal_s66_battery_adc(uint16_t *code) {
	if (!fw89_board_is(FW89_PHONE_S66) && !fw89_board_is(FW89_PHONE_S65))
		return -ENODEV;
	ADC_CLC &= ~MOD_CLC_DISR;
	ADC_CLC |= MOD_CLC_SPEN | MOD_CLC_SBWE | (1u << MOD_CLC_RMC_SHIFT);
	ADC_CLK = (4u << ADC_CLK_K_SHIFT) | (13u << ADC_CLK_L_SHIFT);
	ADC_ANA_CTRL |= ADC_ANA_CTRL_BG_PWUP;
	ADC_CTRL = ADC_CTRL_ADCON;
	hal_udelay(150);
	ADC_CTRL = ADC_CTRL_ADCON | ADC_CTRL_BUFSIZE_7 | ADC_CTRL_MX_M1;
	hal_udelay(40);
	ADC_CTRL |= ADC_CTRL_START;
	uint32_t start = hal_stm_us();
	while (ADC_STAT & ADC_STAT_BUSY) {
		if (hal_stm_us() - start >= 2000) {
			ADC_CTRL = 0;
			return -ETIMEDOUT;
		}
	}
	*code = (uint16_t)(ADC_DATA(0) & 0xfff);
	ADC_CTRL = 0;
	return 0;
}
