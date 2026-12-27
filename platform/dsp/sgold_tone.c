/* SPDX-License-Identifier: MIT */
/*
 * Tones on the SGOLD phones (doc/hw/srt.md, "The player on SGOLD"): the DSP's generator in a call's graph,
 * or in the one that the phone's own routing script gives a tone without a call. FW89 doesn't drive the
 * PMIC's ringer here. The player is lib/srt, in audiod.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <platform/audio_route.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../audio/route_script.h"
#include "fw89_audio.h"
#include "sgold_internal.h"

static uint8_t playing[RS_SELECTORS];
static bool open;

int audio_route_tone_open(enum audio_output output, unsigned int step, struct audio_tone *tone) {
	char what[48];
	/* The stock's four levels in audiod's 16 steps, as audio_call_step() has a call's. */
	const unsigned int level = step < 5 ? 1 : step < 9 ? 2 : step < 13 ? 3 : 4;
	int ret = 0;

	*tone = (struct audio_tone){.rate = 8000, .volume = 10, .in_call = sgold_call_on()};
	if (!tone->in_call) {
		if (open || sgold_ima_running() || dsp_midi_running())
			return -EBUSY;
		memset(playing, 0, sizeof(playing));
		playing[RS_SG_AUDIO_MODE - 1] = RS_SG_MODE_TONE;
		playing[RS_SG_MIC_MUTE - 1] = RS_SG_MIC_ON;
		playing[RS_SG_ASP - 1] = RS_SG_ASP_OFF;
		playing[RS_SG_VOL_PLAYER - 1] = playing[RS_SG_VOL_SPEECH - 1] = (uint8_t)level;
		if (output == AUDIO_HEADSET) {
			playing[RS_SG_DL_DEST - 1] = RS_SG_DL_HEADSET;
			playing[RS_SG_WIRED_ACC - 1] = sgold_headset_kind();
		} else {
			playing[RS_SG_DL_DEST - 1] = RS_SG_DL_SPEAKER;
			playing[RS_SG_MMI_OPT - 1] = output == AUDIO_SPEAKER ? RS_SG_MMI_HANDSFREE : 0;
		}
		snprintf(what, sizeof(what), "audio: tone on the %s, level %u",
		        output == AUDIO_HEADSET     ? "headset"
		        : output == AUDIO_SPEAKER ? "loudspeaker"
		                                  : "earpiece",
		        level);
		ret = dsp_power_hold();
		if (ret < 0)
			return ret;
		ret = sgold_route_request(RS_ON, playing, false, what);
		open = true;
		if (ret < 0)
			audio_route_tone_close();
		tone->volume = (uint8_t)(25 * level);
	}
	tone->param[0] = (int16_t)sgold_route_generator[0];
	tone->param[1] = (int16_t)sgold_route_generator[1];
	return ret;
}

int audio_route_tone(const int16_t block[9]) {
	uint16_t w[11] = {43, (uint16_t)-9}; /* a negative count changes the module in place */

	memcpy(w + 2, block, 9 * sizeof(*block));
	return sgold_route_command(w, 11);
}

int audio_route_tone_close(void) {
	if (!open)
		return 0;
	open = false;
	const int ret = sgold_route_request(RS_OFF, playing, false, "audio: tone off");
	dsp_power_release();
	return ret;
}

int audio_route_srt_table(const uint8_t **data, size_t *size) {
	*data = FW89_SRT_TONES;
	*size = FW89_SRT_TONES_SIZE;
	return FW89_SRT_TONES_SIZE ? 0 : -ENOENT;
}

int audio_route_srt_level(unsigned int step, uint8_t *gain) {
	(void)step;
	(void)gain;
	return -ENOTSUP;
}
int audio_route_srt_gain_get(uint8_t *gain) {
	(void)gain;
	return -ENOTSUP;
}
int audio_route_srt_mono_get(uint8_t *mono) {
	(void)mono;
	return -ENOTSUP;
}
int audio_route_srt_gain_set(uint8_t gain) {
	(void)gain;
	return -ENOTSUP;
}
int audio_route_srt_mono_set(uint8_t mono) {
	(void)mono;
	return -ENOTSUP;
}
int audio_route_srt_ringer(unsigned int note) {
	(void)note;
	return -ENOTSUP;
}
