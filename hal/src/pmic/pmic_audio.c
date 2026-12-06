/* SPDX-License-Identifier: MIT */
/*
 * D1094 audio block. Every sequence is the stock firmware's, in its order (the facts named in
 * hal/pmic_audio.h). The EL71 and the S75 differ only where the stock firmware does.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/pmic_audio.h>
#include <peripheral/pmic/D1094XX.h>

#define PMIC FW89_BOARD_PMIC_I2C_ADDR

#define N(a) (sizeof(a) / sizeof((a)[0]))

#ifdef FW89_BOARD_S75
#define MONO_ON 0x01u
#else
#define MONO_ON 0x02u
#endif

static int write_all(const uint8_t (*regs)[2], size_t n) {
	for (size_t i = 0; i < n; i++) {
		int ret = hal_i2c_write_reg(PMIC, regs[i][0], regs[i][1]);

		if (ret < 0)
			return ret;
	}
	return 0;
}

static int set_bits(uint8_t reg, uint8_t bits) {
	uint8_t v;
	int ret = hal_i2c_read_reg(PMIC, reg, &v, 1);

	return ret < 0 ? ret : hal_i2c_write_reg(PMIC, reg, v | bits);
}

int hal_pmic_audio_init(void) {
	static const uint8_t muted[][2] = {
	        {D1094XX_AMPLIFIER_GAIN_0, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_1, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_2, 0x79},
	        {D1094XX_AMPLIFIER_GAIN_3, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_4_5, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_6, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_7_8, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_9, 0x39},
	        {D1094XX_STEREO_MODE, 0x03},
	};
	int ret = hal_i2c_init();

	if (ret == 0)
		ret = write_all(muted, N(muted));
	if (ret == 0)
		ret = set_bits(D1094XX_SUPPLY_MODE,
		        D1094XX_SUPPLY_MODE_VAUDREGA_MODE | D1094XX_SUPPLY_MODE_VAUDREGB_MODE);
	if (ret == 0)
		ret = set_bits(D1094XX_SUPPLY_ENABLE_1, D1094XX_SUPPLY_ENABLE_1_VAUDREGA_EN);
	return ret;
}

/* DAC_CONTROL: 0x70 for stereo on the EL71's headset, else 0x72; the S75 writes 0x70 then 0x72
 * for stereo (doc/hw/dsp-audio-el71.md fact 49, dsp-audio-s75.md fact 16). */
int hal_pmic_audio_dac(unsigned int rate_code, enum hal_pmic_output output, bool stereo) {
	if (rate_code < HAL_PMIC_DAC_32K || rate_code > HAL_PMIC_DAC_48K)
		return -EINVAL;

	const uint8_t regs[][2] = {
	        {D1094XX_I2S_RX_CONTROL, 0x72},
#ifdef FW89_BOARD_S75
	        {D1094XX_I2S_TX_CONTROL, 0x72},
#endif
	        {D1094XX_STEREO_MODE, 0x03},
	        {D1094XX_SAMPLE_RATE, (uint8_t)(rate_code << D1094XX_SAMPLE_RATE_DAC_SHIFT)},
	};
	int ret = write_all(regs, N(regs));

#ifdef FW89_BOARD_S75
	(void)output;
	if (ret == 0 && stereo)
		ret = hal_i2c_write_reg(PMIC, D1094XX_DAC_CONTROL, 0x70);
	if (ret == 0)
		ret = hal_i2c_write_reg(PMIC, D1094XX_DAC_CONTROL, 0x72);
#else
	if (ret == 0)
		ret = hal_i2c_write_reg(
		        PMIC, D1094XX_DAC_CONTROL, stereo && output == HAL_PMIC_HEADSET ? 0x70 : 0x72);
#endif
	return ret;
}

int hal_pmic_audio_gain(enum hal_pmic_output output, uint8_t gain) {
	if (gain > HAL_PMIC_GAIN_MAX)
		return -EINVAL;
	if (output == HAL_PMIC_SPEAKER)
		return hal_i2c_write_reg(
		        PMIC, D1094XX_AMPLIFIER_GAIN_4_5, D1094XX_AMPLIFIER_GAIN_4_5_PATH_4_SELECT | gain);
	return hal_i2c_write_reg(
	        PMIC, D1094XX_AMPLIFIER_GAIN_7_8, D1094XX_AMPLIFIER_GAIN_7_8_PATH_7_SELECT | gain);
}

int hal_pmic_audio_route(enum hal_pmic_output output, uint8_t gain, bool stereo) {
	static const uint8_t speaker[][2] = {
	        {D1094XX_SWITCH_MUX_4, 0x03},
	        {D1094XX_MONO_CONTROL, MONO_ON},
	};
	const uint8_t headset[][2] = {
	        {D1094XX_SWITCH_MUX_5, 0x0C},
	        {D1094XX_STEREO_CONTROL, stereo ? 0x01 : 0x22},
	};
	int ret;

	if (gain > HAL_PMIC_GAIN_MAX)
		return -EINVAL;
	if (output == HAL_PMIC_SPEAKER)
		ret = write_all(speaker, N(speaker));
	else
		ret = write_all(headset, N(headset));
	return ret < 0 ? ret : hal_pmic_audio_gain(output, gain);
}

int hal_pmic_audio_mute(void) {
	static const uint8_t regs[][2] = {
	        {D1094XX_AMPLIFIER_GAIN_4_5, 0xB9},
	        {D1094XX_AMPLIFIER_GAIN_7_8, 0xB9},
#ifdef FW89_BOARD_S75
	        {D1094XX_AMPLIFIER_GAIN_0, 0x39},
	        {D1094XX_AMPLIFIER_GAIN_1, 0x39},
#endif
	};
	return write_all(regs, N(regs));
}

int hal_pmic_audio_off(void) {
	static const uint8_t regs[][2] = {
	        {D1094XX_MONO_CONTROL, 0},
	        {D1094XX_STEREO_CONTROL, 0},
	        {D1094XX_ADC_CONTROL, 0},
	        {D1094XX_DAC_CONTROL, 0},
#ifndef FW89_BOARD_S75
	        {D1094XX_STEREO_MODE, 0x03},
#endif
	        {D1094XX_PP_AMPLIFIER_1, 0},
	        {D1094XX_PP_AMPLIFIER_1, 0},
	        {D1094XX_PP_AMPLIFIER_2, 0},
	        {D1094XX_PP_AMPLIFIER_2, 0},
	        {D1094XX_PP_ROUTE_1, 0},
	        {D1094XX_PP_ROUTE_2, 0},
	        {D1094XX_MUX_INPUT, 0},
	        {D1094XX_SWITCH_MUX_1, 0},
	        {D1094XX_SWITCH_MUX_2, 0},
	        {D1094XX_SWITCH_MUX_3, 0},
	        {D1094XX_SWITCH_MUX_4, 0},
	        {D1094XX_SWITCH_MUX_5, 0},
	        {D1094XX_SWITCH_MUX_2, 0},
	};
	return write_all(regs, N(regs));
}
