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
#include <hal/pmic_audio.h>
#include <platform/audio_route.h>

#define MUTE HAL_PMIC_GAIN_MUTE

#if defined(FW89_BOARD_S68)
/* The stock S68's media steps (doc/hw/pmic-stock-writes.md, loudspeaker volume steps). */
static const uint8_t speaker_gain[AUDIO_VOLUME_STEPS] = {MUTE, 0x20, 0x1E, 0x1C, 0x1A, 0x18, 0x16,
        0x14, 0x12, 0x10, 0x0E, 0x0C, 0x0A, 0x08, 0x06, 0x04};
#elif defined(FW89_BOARD_S75)
static const uint8_t speaker_gain[AUDIO_VOLUME_STEPS] = {MUTE, 0x23, 0x21, 0x1F, 0x1D, 0x1B, 0x19,
        0x17, 0x15, 0x13, 0x11, 0x0F, 0x0D, 0x0B, 0x09, 0x07};
#else
static const uint8_t speaker_gain[AUDIO_VOLUME_STEPS] = {MUTE, 0x18, 0x16, 0x14, 0x12, 0x10, 0x0E,
        0x0C, 0x0A, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02};
#endif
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
