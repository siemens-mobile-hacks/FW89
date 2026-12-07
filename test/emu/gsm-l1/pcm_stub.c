/* SPDX-License-Identifier: MIT */
/*
 * The PCM output (platform/dsp/pcm.c) needs NuttX; on os/bare the layer-1 test links this in its
 * place, so dsp_init() boots the DSP without it.
 */
#include <stdbool.h>

int dsp_pcm_init(void) {
	return 0;
}

bool dsp_pcm_running(void) {
	return false;
}
