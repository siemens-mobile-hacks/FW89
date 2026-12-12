/* SPDX-License-Identifier: MIT */
/*
 * Gain per volume step from the stock firmware's writes (doc/hw/dsp-audio-el71.md facts 38-39):
 * EL71 loudspeaker 3 dB per step up to step 10, 1.5 dB above; headset 3 dB per step. The S75's
 * curve wasn't traced (D11): only step 12 = 0x0F is known, the other steps assume 3 dB per step.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/pmic_audio.h>
#include <hal/w2182.h>
#include <platform/audio_route.h>

#define MUTE HAL_PMIC_GAIN_MUTE

/* The stock S68's media steps (doc/hw/pmic-stock-writes.md, loudspeaker volume steps). */
static const uint8_t speaker_gain_s68[AUDIO_VOLUME_STEPS] = {MUTE, 0x20, 0x1E, 0x1C, 0x1A, 0x18,
        0x16, 0x14, 0x12, 0x10, 0x0E, 0x0C, 0x0A, 0x08, 0x06, 0x04};
static const uint8_t speaker_gain_s75[AUDIO_VOLUME_STEPS] = {MUTE, 0x23, 0x21, 0x1F, 0x1D, 0x1B,
        0x19, 0x17, 0x15, 0x13, 0x11, 0x0F, 0x0D, 0x0B, 0x09, 0x07};
static const uint8_t speaker_gain_el71[AUDIO_VOLUME_STEPS] = {MUTE, 0x18, 0x16, 0x14, 0x12, 0x10,
        0x0E, 0x0C, 0x0A, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02};
#define speaker_gain                                                                               \
	(fw89_board_is(FW89_PHONE_S68)   ? speaker_gain_s68                                         \
	        : fw89_board_is(FW89_PHONE_S75) ? speaker_gain_s75                                   \
	                                        : speaker_gain_el71)
static const uint8_t headset_gain[AUDIO_VOLUME_STEPS] = {MUTE, 0x2D, 0x2B, 0x29, 0x27, 0x25, 0x23,
        0x21, 0x1F, 0x1D, 0x1B, 0x19, 0x17, 0x15, 0x13, 0x11};

static enum hal_pmic_output pmic_output(enum audio_output output) {
	return output == AUDIO_HEADSET ? HAL_PMIC_HEADSET : HAL_PMIC_SPEAKER;
}

uint8_t audio_route_gain(enum audio_output output, unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE || step > AUDIO_VOLUME_STEPS)
		return MUTE;
	return (output == AUDIO_HEADSET ? headset_gain : speaker_gain)[step - 1];
}

int audio_route_init(void) {
	return hal_pmic_audio_init();
}

int audio_route_start(
        enum audio_output output, unsigned int rate, unsigned int channels, unsigned int step) {
	bool stereo = channels == 2;
	unsigned int code;
	int ret;

	switch (rate) {
		case 32000:
			code = HAL_PMIC_DAC_32K;
			break;
		case 44100:
			code = HAL_PMIC_DAC_44K;
			break;
		case 48000:
			code = HAL_PMIC_DAC_48K;
			break;
		default:
			return -EINVAL;
	}
	if (channels != 1 && channels != 2)
		return -EINVAL;
	if ((ret = hal_pmic_audio_dac(code, pmic_output(output), stereo)) < 0)
		return ret;
	return hal_pmic_audio_route(pmic_output(output), audio_route_gain(output, step), stereo);
}

int audio_route_volume(enum audio_output output, unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE || step > AUDIO_VOLUME_STEPS)
		return -EINVAL;
	return hal_pmic_audio_gain(pmic_output(output), audio_route_gain(output, step));
}

int audio_route_mute(void) {
	return hal_pmic_audio_mute();
}

int audio_route_off(void) {
	return hal_pmic_audio_off();
}

int audio_route_chip_step(unsigned int step, const char **desc, bool *held_off) {
	static const char *const names[AUDIO_CHIP_STEPS] = {
	        "pin bypass off (chip on the host bus, CLK32 on)",
	        "+ 0x028 = 0x32002083 (fact 20, has mode 0xC002's 0x28 bits)",
	        "+ mode 0xC002: 0x810 |= 0x4000",
	        "+ 0x830 |= 0x00010001",
	        "+ 0x018, 0x024, index 5 (fact 20)",
	        "pin bypass on again",
	};
	int ret = -ENODEV;

	*desc = step >= 1 && step <= AUDIO_CHIP_STEPS ? names[step - 1] : "?";
	*held_off = false;
	if (fw89_board_is(FW89_PHONE_S75)) {
		static const enum hal_w2182_stage fact20[] = {
		        HAL_W2182_STAGE_CLK18, HAL_W2182_STAGE_CLK24, HAL_W2182_STAGE_IDX5};

		switch (step) {
			case 1:
				ret = hal_w2182_bypass(false);
				break;
			case 2:
				ret = hal_w2182_stage(HAL_W2182_STAGE_CLK28);
				break;
			case 3:
				ret = hal_w2182_stage(HAL_W2182_STAGE_C002);
				break;
			case 4:
				ret = hal_w2182_stage(HAL_W2182_STAGE_830);
				break;
			case 5:
				ret = 0;
				for (unsigned int i = 0; i < sizeof(fact20) / sizeof(fact20[0]) && ret == 0; i++)
					ret = hal_w2182_stage(fact20[i]);
				break;
			case 6:
				ret = hal_w2182_bypass(true);
				break;
			default:
				ret = -EINVAL;
		}
		*held_off = hal_w2182_flash_held_off();
	} else {
		(void)step;
	}
	return ret;
}

int audio_route_chip_route(bool *held_off) {
	int ret = -ENODEV;

	*held_off = false;
	if (fw89_board_is(FW89_PHONE_S75)) {
		const bool was_bypassed = hal_w2182_bypassed();

		ret = was_bypassed ? hal_w2182_bypass(false) : 0;
		if (ret == 0)
			ret = hal_w2182_stage(HAL_W2182_STAGE_ROUTE);
		if (was_bypassed && hal_w2182_flash_held_off()) {
			const int back = hal_w2182_bypass(true);

			if (ret == 0)
				ret = back;
		}
		*held_off = hal_w2182_flash_held_off();
	}
	return ret;
}

int audio_route_chip_regs(const uint16_t **regs, const uint32_t **stock, uint32_t *stock_id,
        uint32_t *now, size_t n, size_t *count, int *now_ret) {
	if (fw89_board_is(FW89_PHONE_S75)) {
		const int ret = hal_w2182_snapshot(regs, stock, count, stock_id);

		*now_ret = hal_w2182_dump(now, n < *count ? n : *count);
		return ret;
	} else {
		(void)now;
		(void)n;
		*regs = NULL;
		*stock = NULL;
		*stock_id = 0;
		*count = 0;
		*now_ret = -ENODEV;
		return -ENODEV;
	}
}

int audio_route_chip_pins(struct audio_route_chip_pins *p) {
	struct hal_w2182_pins h;
	const int ret = hal_w2182_pins(&h);

	*p = (struct audio_route_chip_pins){
	        .powered = h.powered,
	        .bypassed = h.bypassed,
	        .clk32 = h.clk32,
	        .con2 = h.con2,
	        .clk32_pin = h.clk32_pin,
	        .dif_bypass = h.dif_bypass,
	        .reset = h.reset,
	        .mm_en = h.mm_en,
	};
	for (size_t i = 0; i < sizeof(p->i2s) / sizeof(p->i2s[0]); i++)
		p->i2s[i] = h.i2s[i];
	return ret;
}

int audio_route_pmic_regs(uint8_t values[AUDIO_PMIC_COUNT]) {
	int ret = 0;

	for (unsigned int i = 0; i < AUDIO_PMIC_COUNT; i++) {
		const int r = hal_pmic_read((uint8_t)(AUDIO_PMIC_FIRST + i), &values[i]);

		if (r < 0) {
			values[i] = 0;
			if (ret == 0)
				ret = r;
		}
	}
	return ret;
}
