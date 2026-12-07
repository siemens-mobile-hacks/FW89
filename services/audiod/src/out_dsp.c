/* SPDX-License-Identifier: MIT */
/* audiod's output on the phone: the DSP manager's PCM path (platform/dsp.h), the PMIC's volume
 * steps (platform/audio_route.h) and headset detection (platform/accessory.h). */
#include <errno.h>
#include <string.h>

#include <platform/accessory.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "audiod/service.h"
#include "player.h"

static enum audio_output route(unsigned int output) {
	return output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER;
}

static int o_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	struct dsp_pcm_config c = {
	        .rate = rate,
	        .channels = 2,
	        .output = route(output),
	        .volume = step,
	};

	(void)ctx;
	return dsp_pcm_start(&c);
}

static size_t o_block(void *ctx) {
	(void)ctx;
	return dsp_pcm_block_words();
}

static int o_write(void *ctx, const int16_t *s, size_t n) {
	(void)ctx;
	return dsp_pcm_write(s, n);
}

static int o_volume(void *ctx, unsigned int step) {
	(void)ctx;
	return dsp_pcm_volume(step);
}

static int o_stop(void *ctx) {
	(void)ctx;
	return dsp_pcm_stop();
}

static const struct player_out_ops dsp_ops = {
        .start = o_start,
        .block = o_block,
        .write = o_write,
        .volume = o_volume,
        .stop = o_stop,
};

static int detect(void *ctx) {
	(void)ctx;
	return accessory_detect() == ACCESSORY_HEADSET ? AUDIOD_OUT_HEADSET : AUDIOD_OUT_SPEAKER;
}

int audiod_platform_config(struct audiod_config *cfg) {
	struct dsp_info info;

	dsp_get_info(&info);
	if (info.state)
		return info.state;
	memset(cfg, 0, sizeof(*cfg));
	cfg->out = &dsp_ops;
	cfg->priorities = true;
	cfg->accessory = detect;
	accessory_init();
	/* A PMIC gain code is 1.5 dB (doc/hw/dsp-audio-el71.md fact 39); step 1 mutes. */
	for (unsigned int o = 0; o < 2; o++) {
		uint8_t top = audio_route_gain(route(o), AUDIO_VOLUME_STEPS);

		cfg->step_db10[o][0] = cfg->step_db10[o][1] = -1000;
		for (unsigned int s = 2; s <= AUDIO_VOLUME_STEPS; s++)
			cfg->step_db10[o][s] = (int16_t)(-15 * ((int)audio_route_gain(route(o), s) - top));
	}
	return 0;
}
