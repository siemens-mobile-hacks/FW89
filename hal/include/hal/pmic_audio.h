/* SPDX-License-Identifier: MIT */
/*
 * The D1094 PMIC's audio block on I2C (doc/hw/dsp-audio-el71.md facts 12-13, 32-36 and 49,
 * dsp-audio-s75.md facts 5, 10 and 16): the audio supply and every gain muted at start. The
 * paths and gains while audio plays are the stock audio-routing script's writes
 * (hal_pmic_script_write(), platform/dsp/routing.c, D85).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Gain code: 0x00 is the loudest, each code 1.5 dB less in the emulator's model; 0x39 mutes. */
#define HAL_PMIC_GAIN_MUTE 0x39u
#define HAL_PMIC_GAIN_MAX  0x3Fu

/* I2C, the audio regulators, and every audio gain muted as the stock firmware's boot does. */
int hal_pmic_audio_init(void);
