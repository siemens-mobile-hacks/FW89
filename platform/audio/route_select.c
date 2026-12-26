/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "route_select.h"

static int sm_voice(unsigned int rate) {
	static const unsigned int rates[] = {
	        8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};

	for (unsigned int i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
		if (rates[i] == rate)
			return (int)i;
	return -1;
}

uint8_t route_select_volume(unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE)
		step = AUDIO_VOLUME_MUTE;
	if (step > AUDIO_VOLUME_STEPS)
		step = AUDIO_VOLUME_STEPS;
	return (uint8_t)(step - 1);
}

int route_select(enum audio_route_user user, const struct audio_route_config *c,
        enum audio_headset headset, uint8_t sel[RS_SELECTORS], int *device) {
	static const uint8_t formats[AUDIO_ROUTE_USERS] = {
	        [AUDIO_ROUTE_PCM] = RS_FORMAT_PCM0,
	        [AUDIO_ROUTE_MIDI] = RS_FORMAT_SSE160,
	        [AUDIO_ROUTE_CALL] = RS_FORMAT_CALL,
	        [AUDIO_ROUTE_RECORD] = RS_FORMAT_AMR,
	        [AUDIO_ROUTE_TONE] = RS_FORMAT_SRTDSP,
	};
	const int rate = sm_voice(c->rate);
	const bool call = user == AUDIO_ROUTE_CALL, record = user == AUDIO_ROUTE_RECORD;
	const bool earpiece = call || user == AUDIO_ROUTE_TONE; /* the outputs a call has */
	enum audio_output output = c->output;

	if (rate < 0 || (c->channels != 1 && c->channels != 2) || output > AUDIO_EARPIECE ||
	        (output == AUDIO_EARPIECE && !earpiece) || (c->muted && !call))
		return -EINVAL;
	/* The cable has no microphone, and no routes with one (facts 66 and 68). */
	if (output == AUDIO_HEADSET && headset == AUDIO_HEADSET_CABLE) {
		if (earpiece)
			output = AUDIO_EARPIECE;
		else if (record)
			output = AUDIO_SPEAKER;
	}
	memset(sel, 0, RS_SELECTORS);
	sel[RS_SEL_FORMAT - 1] = formats[user];
	if (output == AUDIO_HEADSET) {
		sel[RS_SEL_ACTION - 1] = record ? RS_ACTION_RECORD_WIRED : RS_ACTION_WIRED;
		/* The music cable's own route has one fixed, loud level (fact 65). */
		sel[RS_SEL_WIRED_ACC - 1] = headset == AUDIO_HEADSET_MONO ? RS_WIRED_HSET_MONO
		                                                          : RS_WIRED_HSET_ST;
	} else {
		sel[RS_SEL_ACTION - 1] = record ? RS_ACTION_RECORD : RS_ACTION_SPEAKER;
	}
	if (earpiece && output == AUDIO_SPEAKER)
		sel[RS_SEL_MMI_OPT - 1] = RS_MMI_HANDSFREE;
	if (c->muted)
		sel[RS_SEL_AUDIO_MUTE - 1] = RS_MUTE_UPLINK;
	sel[RS_SEL_VOLUME - 1] = route_select_volume(c->step);
	sel[RS_SEL_SM_VOICE - 1] = (uint8_t)rate;
	sel[RS_SEL_SAMPLE_CHN - 1] = c->channels == 2 ? RS_CHN_STEREO : RS_CHN_MONO;
	*device = sel[RS_SEL_ACTION - 1];
	return 0;
}
