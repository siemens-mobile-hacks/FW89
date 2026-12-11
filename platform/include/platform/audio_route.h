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
#include <stddef.h>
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

/*
 * S75 bring-up: the stock's I2S routing in the chip (doc/hw/w2182.md fact 66): out of the pin
 * bypass, the routing writes, back into the bypass (the state the stock plays its melody in).
 * The UI must not draw meanwhile. *held_off as above; -ENODEV on other boards or without the chip.
 */
int audio_route_chip_route(bool *held_off);

/*
 * S75 bring-up: the W2182 registers the stock uses (hal_w2182_snapshot(), hal_w2182_dump()):
 * *regs and *stock as the stock left them before FW89's reset (memory card boot; the result
 * -ENODATA after a RAM boot), and now[] read from the chip now (its own result in *now_ret).
 * -ENODEV on other boards.
 */
int audio_route_chip_regs(const uint16_t **regs, const uint32_t **stock, uint32_t *stock_id,
        uint32_t *now, size_t n, size_t *count, int *now_ret);
/*
 * S75 bring-up: the SGOLD2 side of the chip's paths, read only: pin bypass, CLK32 (CGU_CON2 and
 * GPIO 61), the chip's power and bypass pins and the I2S2 pins' GPIO configurations. -ENODEV on
 * other boards.
 */
struct audio_route_chip_pins {
	bool powered, bypassed, clk32;
	uint32_t con2, clk32_pin, dif_bypass, reset, mm_en;
	uint32_t i2s[6]; /* CLK0, RX, TX, WA0, CLK1, WA1 */
};
int audio_route_chip_pins(struct audio_route_chip_pins *p);

/* The PMIC's audio registers 0x40-0x5D read now (read only; 0 or the first read's error). */
#define AUDIO_PMIC_FIRST 0x40u
#define AUDIO_PMIC_COUNT 0x1Eu
int audio_route_pmic_regs(uint8_t values[AUDIO_PMIC_COUNT]);
