/* SPDX-License-Identifier: MIT */
/*
 * The wired headset on the SGOLD phones: the requests of the phone's own stock routing script for a song,
 * the synth and the headset's microphone (doc/hw/sgold-board-facts.md, "The headset"). The script does the
 * DSP's set-up and the PMIC's; what plays sends its own start and stop.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <hal/pmic_audio.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../audio/route_script.h"
#include "sgold_internal.h"

#define GAIN      0x53 /* AMPLIFIER_GAIN_7_8 */
#define STEPS_MAX 14u

static uint8_t kind = RS_SG_WIRED_STEREO;
static uint8_t gains[STEPS_MAX], step;
static unsigned int steps;
static uint8_t playing[RS_SELECTORS]; /* the request that plays */
static bool on, rings;

void audio_route_headset(enum audio_headset which) {
	kind = which == AUDIO_HEADSET_MONO ? RS_SG_WIRED_MONO : RS_SG_WIRED_STEREO;
}

uint8_t sgold_headset_kind(void) {
	return kind;
}

static void set_volume(uint8_t sel[RS_SELECTORS], unsigned int s) {
	sel[RS_SG_VOL_PLAYER - 1] = (uint8_t)(s + 1);
	/* The stock's request builder gives the call's volume the same step as far as it goes. */
	sel[RS_SG_VOL_SPEECH - 1] = s + 1 < RS_SG_VOLUMES ? (uint8_t)(s + 1) : RS_SG_VOLUMES - 1;
}

static void song(uint8_t sel[RS_SELECTORS], bool midi) {
	memset(sel, 0, RS_SELECTORS);
	sel[RS_SG_WIRED_ACC - 1] = kind;
	sel[RS_SG_DL_DEST - 1] = RS_SG_DL_HEADSET;
	sel[RS_SG_AUDIO_MODE - 1] = RS_SG_MODE_PLAY;
	sel[RS_SG_DL_PCM0 - 1] = RS_SG_PCM0_ADPCM;
	sel[RS_SG_PCM0_RATE - 1] = midi ? RS_SG_FREQ32 : RS_SG_FREQ16;
	sel[RS_SG_MIC_MUTE - 1] = RS_SG_MIC_ON;
	sel[RS_SG_ASP - 1] = rings ? RS_SG_ASP_ON : RS_SG_ASP_OFF;
	set_volume(sel, step);
}

static int no_dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *words, size_t n) {
	(void)ctx, (void)pipe, (void)id, (void)words, (void)n;
	return 0;
}
static int no_wait(void *ctx, unsigned int ms) {
	(void)ctx, (void)ms;
	return 0;
}
static int no_ext(void *ctx, unsigned int op, unsigned int value) {
	(void)ctx, (void)op, (void)value;
	return 0;
}
static int no_supply(void *ctx, bool enable) {
	(void)ctx, (void)enable;
	return 0;
}
static int see_gain(void *ctx, uint8_t reg, uint8_t value) {
	if (reg == GAIN)
		*(uint8_t *)ctx = value;
	return 0;
}

unsigned int sgold_headset_steps(const uint8_t **gain) {
	static const struct rs_ops look = {
	        .pmic = see_gain, .dsp = no_dsp, .wait_ms = no_wait, .ext = no_ext, .supply = no_supply};

	*gain = gains;
	while (steps < STEPS_MAX) {
		uint8_t sel[RS_SELECTORS], value = HAL_PMIC_GAIN_MUTE;

		song(sel, false);
		set_volume(sel, steps);
		if (sgold_route_simulate(sel, &look, &value) < 0 || (value & 0x3f) == HAL_PMIC_GAIN_MUTE)
			break;
		gains[steps++] = value;
	}
	return steps;
}

void sgold_headset_rings(bool now) {
	rings = now;
}

int sgold_headset_step(unsigned int s) {
	char what[40];

	if (s == step || !on) {
		step = (uint8_t)s;
		return 0;
	}
	step = (uint8_t)s;
	set_volume(playing, step);
	snprintf(what, sizeof(what), "audio: headset volume %u", step + 1u);
	return sgold_route_request(RS_CHANGE, playing, false, what);
}

int sgold_headset_play(bool enable, bool midi) {
	char what[64];
	int ret;

	if (!enable) {
		on = false;
		return sgold_route_request(RS_OFF, playing, false, "audio: headset off");
	}
	song(playing, midi);
	snprintf(what, sizeof(what), "audio: %s headset, %u kHz, volume %u%s",
	        kind == RS_SG_WIRED_MONO ? "mono" : "stereo", midi ? 32 : 16, step + 1u, rings ? ", rings" : "");
	ret = sgold_route_request(RS_ON, playing, false, what);
	on = ret == 0;
	return ret;
}

int sgold_headset_record(bool enable, bool wide) {
	uint8_t sel[RS_SELECTORS] = {
	        [RS_SG_WIRED_ACC - 1] = kind,
	        [RS_SG_UL_SOURCE - 1] = RS_SG_UL_HEADSET,
	        [RS_SG_AUDIO_MODE - 1] = RS_SG_MODE_RECORD,
	        [RS_SG_VOICE_MEMO - 1] = RS_SG_MEMO_RECORD,
	        [RS_SG_MIC_MUTE - 1] = RS_SG_MIC_ON,
	        [RS_SG_ASP - 1] = RS_SG_ASP_OFF,
	};

	return sgold_route_request(enable ? RS_ON : RS_OFF, sel, enable && wide,
	        enable ? "audio: headset's microphone" : "audio: headset's microphone off");
}
