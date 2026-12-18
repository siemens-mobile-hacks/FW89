/* SPDX-License-Identifier: MIT */
/* S66 mono speaker via the stock 0602 DSP transport. */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <audiod/service.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../decoder/src/ima_tables.h"
#include "player.h"

struct encoder {
	int predictor;
	int index;
	unsigned int step;
	unsigned int words_left;
	int16_t carry[4];
	unsigned int saved;
	int16_t mono[324];
};

static struct encoder speaker;
static unsigned int write_errors;

static unsigned int nibble(struct encoder *e, int sample) {
	int diff = sample - e->predictor;
	int step = ima_steps[e->index];
	unsigned int code = diff < 0 ? 8 : 0;
	int mag = diff < 0 ? -diff : diff;
	/* Successive comparisons avoid software division on ARMv5. */
	mag *= 4;
	for (int bit = 4; bit; bit >>= 1) {
		if (mag >= step * bit) {
			code |= bit;
			mag -= step * bit;
		}
	}
	int delta = ((2 * (int)(code & 7) + 1) * step) >> 3;
	int pred = e->predictor + (diff < 0 ? -delta : delta);
	e->predictor = pred < INT16_MIN ? INT16_MIN : pred > INT16_MAX ? INT16_MAX : pred;
	int index = e->index + ima_index[code];
	e->index = index < 0 ? 0 : index > 88 ? 88 : index;
	return code;
}

static int start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	if (rate != 16000 || output != AUDIOD_OUT_SPEAKER)
		return -ENOTSUP;
#ifdef FW89_RAMBOOT
	/* Only the output thread calls start. The DSP stays loaded across
	 * tracks. Never retry a partial boot on an unknown DSP state. */
	static bool attempted;
	static int result;
	if (!attempted) {
		attempted = true;
		result = dsp_init();
		if (result < 0)
			printf("audio: dsp start %d\n", result);
	}
	if (result < 0)
		return result;
#endif
	struct encoder *e = ctx;
	memset(e, 0, sizeof(*e));
	e->step = step;
	e->saved = 4;
	write_errors = 0;
	/* The stock idles at 52 MHz, not 26, while it plays (doc/hw/sgold-s66-clocks.md). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	printf("audio: s66 start rate=%u step=%u\n", rate, step);
	return 0;
}

static size_t block(void *ctx) {
	(void)ctx;
	return 640;
}

static int volume(void *ctx, unsigned int step) {
	((struct encoder *)ctx)->step = step;
	printf("audio: s66 volume step=%u\n", step);
	return 0;
}

static int downmix(const struct encoder *e, const int16_t *samples) {
	int mono = (samples[0] + samples[1]) / 2;
	if (e->step <= 2)
		return e->step == 2 ? mono / 256 : 0;
	return mono;
}

static int write_block(void *ctx, const int16_t *samples, size_t n) {
	struct encoder *e = ctx;
	if (n != block(ctx))
		return -EINVAL;

	/* Each 505-sample block has one predictor and 126 words of
	 * differences. Every fourth header replaces a word in the next
	 * slot. Four initial zero samples cover that variable lead. */
	memcpy(e->mono, e->carry, e->saved * sizeof(*e->carry));
	for (unsigned int i = 0; i < 320; ++i)
		e->mono[e->saved + i] = downmix(e, samples + 2 * i);
	const int16_t *src = e->mono;
	uint16_t packet[96] = {0};
	for (unsigned int slot = 0; slot < 4; ++slot) {
		uint16_t *frame = packet + 24 * slot;
		unsigned int words = e->saved ? 20 : 19;
		e->saved += 80 - words * 4;
		frame[0] = 0xffff;
		frame[1] = words;
		uint16_t *p = frame + 2;
		for (unsigned int i = 0; i < words; ++i) {
			if (!e->words_left) {
				frame[0] = i;
				frame[1] += 2;
				e->predictor = *src++;
				*p++ = e->predictor;
				*p++ = e->index;
				--e->saved;
				e->words_left = 126;
			}
			for (unsigned int n = 0; n < 4; ++n)
				*p |= nibble(e, *src++) << (4 * n);
			++p;
			--e->words_left;
		}
	}
	memcpy(e->carry, src, e->saved * sizeof(*e->carry));
	int err = sgold_ima_write(packet);
	if (err < 0 && write_errors++ < 3)
		printf("audio: s66 write %d (error %u)\n", err, write_errors);
	return err;
}

static int stop(void *ctx) {
	(void)ctx;
	int err = sgold_ima_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	printf("audio: s66 stop %d, %u write errors\n", err, write_errors);
	return err;
}

static int key_click(void *ctx) {
	(void)ctx;
	return sgold_key_click();
}

static const struct player_out_ops ops = {
        .start = start,
        .block = block,
        .write = write_block,
        .volume = volume,
        .stop = stop,
        .key_click = key_click,
        .fixed_rate = 16000,
        .mono = true,
};

int audiod_platform_config(struct audiod_config *cfg) {
	*cfg = (struct audiod_config){
	        .out = &ops, .out_ctx = &speaker, .priorities = true, .ring_ms = 500};
	/* The fixed analog route has no volume control. At minimum level use
	 * 1/256 amplitude. All intermediate gains come from audiod_gain(). */
	cfg->step_db10[AUDIOD_OUT_SPEAKER][2] = -482;
	return 0;
}
