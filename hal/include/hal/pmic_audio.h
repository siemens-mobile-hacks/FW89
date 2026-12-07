/* SPDX-License-Identifier: MIT */
/*
 * The D1094 PMIC's audio block on I2C (doc/hw/dsp-audio-el71.md facts 12-13, 32-36 and 49,
 * dsp-audio-s75.md facts 5, 10 and 16): the audio supply, the DAC that takes the DSP's I2S
 * output, the loudspeaker (MONO) and headset (STEREO) outputs and their analogue gains. The
 * register values are the stock firmware's for each board.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Gain code: 0x00 is the loudest, each code 1.5 dB less in the emulator's model; 0x39 mutes. */
#define HAL_PMIC_GAIN_MUTE 0x39u
#define HAL_PMIC_GAIN_MAX  0x3Fu

enum hal_pmic_output {
	HAL_PMIC_SPEAKER, /* the loudspeaker on the MONO output */
	HAL_PMIC_HEADSET, /* the system connector's STEREO output */
};

/* DAC rate codes (SAMPLE_RATE bits 7:4) of the three I2S clock families. */
#define HAL_PMIC_DAC_32K 6u
#define HAL_PMIC_DAC_44K 7u
#define HAL_PMIC_DAC_48K 8u

/* I2C, the audio regulators, and every audio gain muted as the stock firmware's boot does. */
int hal_pmic_audio_init(void);

/* The I2S receiver and the DAC at a rate code, for a mono or stereo stream to the output. */
int hal_pmic_audio_dac(unsigned int rate_code, enum hal_pmic_output output, bool stereo);
/* Routes the DAC to the output and sets its gain (code, or HAL_PMIC_GAIN_MUTE). */
int hal_pmic_audio_route(enum hal_pmic_output output, uint8_t gain, bool stereo);
/* The output's gain alone. */
int hal_pmic_audio_gain(enum hal_pmic_output output, uint8_t gain);
/* Stop, first step: both outputs (and on the S75 the earpiece paths) muted. */
int hal_pmic_audio_mute(void);
/* Stop, second step: DAC, outputs, switches and muxes off. */
int hal_pmic_audio_off(void);
