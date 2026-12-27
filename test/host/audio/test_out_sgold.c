/* SPDX-License-Identifier: MIT */
/* The S65's and S66's output (out_sgold.c): packets that come back out of the queue are encoded again
 * to the same words, so nothing is heard of it. */
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <audiod/service.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "player.h"

#define BLOCKS 60u

static uint16_t line[BLOCKS][96];
static unsigned int sent, played;

int sgold_ima_write(const uint16_t packet[96]) {
	memcpy(line[sent++], packet, sizeof(line[0]));
	return 0;
}
unsigned int sgold_ima_queued(void) { return sent - played; }
unsigned int sgold_ima_take_back(unsigned int max) {
	unsigned int n = sent - played;
	n = n > max ? max : n;
	sent -= n;
	return n;
}
int sgold_ima_stop(void) { return 0; }
void sgold_ima_stats(struct sgold_ima_stats *out) { *out = (struct sgold_ima_stats){0}; }
static unsigned int midi_q15;
int sgold_midi_gain(uint16_t q15) { midi_q15 = q15; return 0; }
int sgold_key_click(void) { return 0; }
int dsp_midi_bank(struct dsp_midi_bank *bank) { (void)bank; return -1; }
int dsp_midi_start(enum audio_output o, unsigned int step, const uint16_t *f) { (void)o, (void)step, (void)f; return 0; }
int dsp_midi_write(const uint16_t *f) { (void)f; return 0; }
int dsp_midi_stop(void) { return 0; }
void cpu_request(enum cpu_client client, enum cpu_level level) { (void)client, (void)level; }

static bool has_speaker = true;
bool sgold_audio_has_speaker(void) { return has_speaker; }

static const uint8_t gain[] = {0x8f, 0x8b, 0x87, 0x83};
static unsigned int amplifier = 99;
unsigned int sgold_audio_steps(const uint8_t **codes) {
	*codes = gain;
	return 4;
}
int sgold_audio_step(unsigned int step) {
	assert(step < 4);
	amplifier = step;
	return 0;
}

/* The amplifier's and the digital gain together fall evenly over the volume's levels, and only the
 * top level is the amplifier's loudest without a digital gain. */
static void test_volume(const struct audiod_config *cfg) {
	const struct player_out_ops *out = cfg->out;
	double last = 1;

	for (unsigned int level = 20; level; level--) {
		struct audiod_volume v;
		audiod_volume_map(cfg->step_db10[AUDIOD_OUT_SPEAKER], level, &v);
		assert(!out->volume(cfg->out_ctx, v.step));
		midi_q15 = 0;
		assert(!out->midi_gain(cfg->out_ctx, v.step, v.gain));
		double db = 20 * log10(midi_q15 / 32768.) - 1.5 * (gain[amplifier] - gain[3]);
		assert(fabs(db + 48.2 * (20 - level) / 19) < .3 && db < last);
		assert(level < 20 || (amplifier == 3 && midi_q15 == 32768));
		/* The amplifier does what it can: less than a step is left while it isn't at its quietest. */
		assert(!amplifier || midi_q15 > 16384 * .99);
		last = db;
	}
	assert(!out->start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER, 14) && amplifier == 1);
	assert(!out->midi_start(cfg->out_ctx, AUDIOD_OUT_SPEAKER, 9, NULL) && amplifier == 0);
}

int main(void) {
	struct audiod_config cfg;
	static int16_t pcm[BLOCKS][640];
	static uint16_t want[BLOCKS][96];

	assert(!audiod_platform_config(&cfg));
	const struct player_out_ops *out = cfg.out;
	test_volume(&cfg);
	assert(out->take_back && out->back_max == SGOLD_IMA_DEPTH * out->block(cfg.out_ctx));
	for (unsigned int i = 0; i < BLOCKS * 320; i++)
		pcm[i / 320][2 * (i % 320)] = pcm[i / 320][2 * (i % 320) + 1] =
		        (int16_t)(9000 * sin(i * .13) + rand() % 4000 - 2000);

	assert(!out->start(cfg.out_ctx, 16000, AUDIOD_OUT_SPEAKER, AUDIOD_STEPS));
	for (unsigned int i = 0; i < BLOCKS; i++)
		assert(!out->write(cfg.out_ctx, pcm[i], 640));
	memcpy(want, line, sizeof(want));

	sent = 0;
	assert(!out->start(cfg.out_ctx, 16000, AUDIOD_OUT_SPEAKER, AUDIOD_STEPS));
	for (unsigned int i = 0, step = 0; i < BLOCKS; i++) {
		assert(!out->write(cfg.out_ctx, pcm[i], 640));
		played = sent > SGOLD_IMA_DEPTH ? sent - SGOLD_IMA_DEPTH : 0;
		if (i % 7 == 6 && i < BLOCKS - 1) { /* a pause, or another volume, of all lengths */
			size_t max = (1 + step++ % SGOLD_IMA_DEPTH) * 640u;
			size_t n = out->take_back(cfg.out_ctx, max);
			assert(n && n <= max && n % 640 == 0);
			for (unsigned int j = (unsigned int)(i + 1 - n / 640); j <= i; j++)
				assert(!out->write(cfg.out_ctx, pcm[j], 640));
		}
	}
	assert(sent == BLOCKS && !memcmp(want, line, sizeof(want)));

	has_speaker = false; /* a phone no board matches */
	assert(out->start(cfg.out_ctx, 16000, AUDIOD_OUT_SPEAKER, AUDIOD_STEPS) == -ENODEV);
	puts("PASS");
	return 0;
}
