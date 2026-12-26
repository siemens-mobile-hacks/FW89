/* SPDX-License-Identifier: MIT */
/*
 * platform/audio/route_select.c on the host, for test/host/tools/test_route_select.py: every
 * combination of a user, an output, a headset, a rate and the channels at two steps, one per line:
 *
 *   USER OUTPUT HEADSET MUTED RATE CHANNELS STEP: RESULT DEVICE SELECTOR...
 */
#include <stdio.h>

#include "route_select.h"

int main(void) {
	static const char *const users[AUDIO_ROUTE_USERS] = {[AUDIO_ROUTE_PCM] = "pcm",
	        [AUDIO_ROUTE_MIDI] = "midi",
	        [AUDIO_ROUTE_CALL] = "call",
	        [AUDIO_ROUTE_RECORD] = "record",
	        [AUDIO_ROUTE_TONE] = "tone"};
	static const char *const outputs[] = {[AUDIO_SPEAKER] = "speaker", [AUDIO_HEADSET] = "headset",
	        [AUDIO_EARPIECE] = "earpiece"};
	static const char *const headsets[] = {[AUDIO_HEADSET_STEREO] = "stereo",
	        [AUDIO_HEADSET_MONO] = "mono", [AUDIO_HEADSET_CABLE] = "cable"};
	static const unsigned int rates[] = {8000, 16000, 32000, 44100, 48000, 44000};

	for (unsigned int u = 0; u < AUDIO_ROUTE_USERS; u++)
		for (unsigned int o = 0; o < sizeof(outputs) / sizeof(outputs[0]); o++)
			for (unsigned int h = 0; h < sizeof(headsets) / sizeof(headsets[0]); h++)
				for (unsigned int r = 0; r < sizeof(rates) / sizeof(rates[0]); r++)
					for (unsigned int chn = 0; chn <= 3; chn++)
						for (unsigned int n = 0; n < 6; n++) {
							const unsigned int step = 2 + 7 * (n / 2), muted = n % 2;
							const struct audio_route_config c = {.output = (enum audio_output)o,
							        .rate = rates[r], .channels = chn, .step = step, .muted = muted};
							uint8_t sel[RS_SELECTORS] = {0};
							int device = -1;
							int ret = route_select((enum audio_route_user)u, &c,
							        (enum audio_headset)h, sel, &device);

							printf("%s %s %s %u %u %u %u: %d %d", users[u], outputs[o], headsets[h],
							        muted, rates[r], chn, step, ret, device);
							for (unsigned int i = 0; i < RS_SELECTORS; i++)
								printf(" %u", sel[i]);
							printf("\n");
						}
	return 0;
}
