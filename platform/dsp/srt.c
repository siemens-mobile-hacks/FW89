/* SPDX-License-Identifier: MIT */
/*
 * The stock's SRT tones (doc/hw/srt.md): the image's own copy of the table (bundled at build
 * time, D124) and the player's outputs on the stock's paths. The player itself is lib/srt, in
 * audiod, which drives its clock from its output thread through these.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>
#include <hal/ringin.h>
#include <platform/audio_route.h>

#include "stream.h"

#define PMIC_GAIN_0 0x40u
#define PMIC_MONO   0x42u

static int out_gain_get(void *ctx, uint8_t *value) {
	(void)ctx;
	return hal_pmic_read(PMIC_GAIN_0, value);
}

static int out_mono_get(void *ctx, uint8_t *value) {
	(void)ctx;
	return hal_pmic_read(PMIC_MONO, value);
}

static int out_gain_set(void *ctx, uint8_t value) {
	(void)ctx;
	return hal_pmic_script_write(PMIC_GAIN_0, value);
}

static int out_mono_set(void *ctx, uint8_t value) {
	(void)ctx;
	return hal_pmic_script_write(PMIC_MONO, value);
}

static int out_ringer(void *ctx, unsigned int note) {
	(void)ctx;
	hal_ringin_note(note);
	return 0;
}

static struct dsp_stock_entry e;

static int table(void) {
	return dsp_bundled_entry(DSP_STOCK_SRT_TONES, 0, &e);
}

int audio_route_srt_table(const uint8_t **data, size_t *size) {
	int ret = table();

	if (ret)
		return ret;
	*data = e.data;
	*size = e.size;
	return 0;
}

int audio_route_srt_gain_get(uint8_t *gain) {
	return out_gain_get(NULL, gain);
}

int audio_route_srt_mono_get(uint8_t *mono) {
	return out_mono_get(NULL, mono);
}

int audio_route_srt_gain_set(uint8_t gain) {
	return out_gain_set(NULL, gain);
}

int audio_route_srt_mono_set(uint8_t mono) {
	return out_mono_set(NULL, mono);
}

int audio_route_srt_level(unsigned int step, uint8_t *gain) {
	*gain = audio_route_gain(AUDIO_SPEAKER, step);
	return 0;
}

int audio_route_srt_ringer(unsigned int note) {
	return out_ringer(NULL, note);
}

