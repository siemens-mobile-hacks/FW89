/* SPDX-License-Identifier: MIT */
/*
 * Analogue audio routing (doc/architecture.md section 6, "Audio"): the PMIC paths from the DAC
 * to the loudspeaker or the headset and their gain per volume step. The DSP side of playback is
 * platform/dsp.h; this is the part platform/dsp calls at start, stop and volume changes.
 *
 * Volume steps run from 1 (mute) to AUDIO_VOLUME_STEPS, as in the stock firmware
 * (doc/hw/dsp-audio-el71.md facts 16-19 and 38-39).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum audio_output {
	AUDIO_SPEAKER,
	AUDIO_HEADSET,
};

#define AUDIO_VOLUME_STEPS 16
#define AUDIO_VOLUME_MUTE  1

/* PMIC audio supply and every gain muted; once at start-up. */
int audio_route_init(void);
/* The DAC at the rate's clock family (32000, 44100 or 48000), for 1 or 2 channels, routed to the
 * output at step. */
int audio_route_start(
        enum audio_output output, unsigned int rate, unsigned int channels, unsigned int step);
int audio_route_volume(enum audio_output output, unsigned int step);
/* Gains muted (first half of the stock stop) and the paths off (second half). */
int audio_route_mute(void);
int audio_route_off(void);

/* The PMIC gain code for a step (for dsp-info and the tests). */
uint8_t audio_route_gain(enum audio_output output, unsigned int step);

/*
 * S75 bring-up: one step of the W2182 audio probe (doc/hw/w2182.md, "Audio"), cumulative from 1
 * to AUDIO_CHIP_STEPS: 1 the display's pin bypass off (CLK32 on), 2-5 stock register writes, 6
 * the pin bypass on again. *desc names the step; *held_off is hal/w2182's flash LED hold-off
 * after it. -ENODEV on other boards or without the chip, -EINVAL for an unknown step.
 */
#define AUDIO_CHIP_STEPS 6
int audio_route_chip_step(unsigned int step, const char **desc, bool *held_off);
