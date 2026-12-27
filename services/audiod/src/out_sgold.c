/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' mono speaker via the stock 0602 DSP transport, a wireless sink (wireless.h), and
 * MIDI on the DSP's synth with the Siemens bank (doc/audiod.md "MIDI"). */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <audiod/service.h>
#ifdef FW89_BLUETOOTH
#include <bluetooth/audio.h>
#endif
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../decoder/src/ima_tables.h"
#include "player.h"
#include "wireless.h"

struct encoder {
	int predictor;
	int index;
	unsigned int step;
	unsigned int words_left;
	int16_t carry[4];
	unsigned int saved;
};

static struct encoder speaker;
/* The encoder before each packet that the queue may give back. */
#define PAST (SGOLD_IMA_DEPTH + 1u)
static struct encoder past[PAST];
static unsigned int written;
static unsigned int write_errors;
static int peak; /* of the samples sent, for the log */

/* audiod's last `steps` steps are the speaker's own, which the stock uses. Below the quietest of them
 * the rest is digital, down to step 2, SPAN below the loudest. */
#define SPAN 482 /* tenths of a dB: 1/256 */
static unsigned int steps;
static uint16_t lowest_gain; /* Q15, step 2's */

static int set_step(unsigned int step) {
	return steps && step + steps > AUDIOD_STEPS ? sgold_audio_step(step + steps - AUDIOD_STEPS - 1)
	                                            : sgold_audio_step(0);
}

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

static int dsp_ready(void) {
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
	return result;
#else
	return 0;
#endif
}

static bool live;

static void set_live(void *ctx, bool on) {
	(void)ctx;
	live = on;
}

static int start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	int sink = wireless_start(rate, live);
	if (sink > 0)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	if (sink)
		return sink < 0 ? sink : 0;
	if (rate != 16000 || output != AUDIOD_OUT_SPEAKER)
		return -ENOTSUP;
	if (!sgold_audio_has_speaker())
		return -ENODEV;
	int ready = dsp_ready();
	if (ready < 0)
		return ready;
	struct encoder *e = ctx;
	memset(e, 0, sizeof(*e));
	e->step = step;
	e->saved = 4;
	write_errors = 0;
	peak = 0;
	set_step(step);
	/* The stock idles at 52 MHz, not 26, while it plays (doc/hw/sgold-s66-clocks.md). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	printf("audio: s66 start rate=%u step=%u\n", rate, step);
	return 0;
}

static size_t block(void *ctx) {
	(void)ctx;
	return wireless_on() ? wireless_block() : 640;
}

static int volume(void *ctx, unsigned int step) {
	((struct encoder *)ctx)->step = step;
	if (wireless_on())
		return 0;
	printf("audio: s66 volume step=%u\n", step);
	return set_step(step);
}

static int downmix(const struct encoder *e, const int16_t *samples) {
	int mono = (samples[0] + samples[1]) / 2;
	if (e->step <= 2)
		return e->step == 2 ? mono * lowest_gain / 32768 : 0;
	return mono;
}

static int write_block(void *ctx, const int16_t *samples, size_t n) {
	struct encoder *e = ctx;
	static int16_t mono[324];
	if (wireless_on())
		return wireless_write(samples, n);
	if (n != block(ctx))
		return -EINVAL;
	past[written++ % PAST] = *e;

	/* Each 505-sample block has one predictor and 126 words of
	 * differences. Every fourth header replaces a word in the next
	 * slot. Four initial zero samples cover that variable lead. */
	memcpy(mono, e->carry, e->saved * sizeof(*e->carry));
	for (unsigned int i = 0; i < 320; ++i) {
		int v = downmix(e, samples + 2 * i);
		mono[e->saved + i] = v;
		peak = v > peak ? v : -v > peak ? -v : peak;
	}
	const int16_t *src = mono;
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
			for (unsigned int k = 0; k < 4; ++k)
				*p |= nibble(e, *src++) << (4 * k);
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

static size_t queued(void *ctx) {
	return wireless_on() ? 0 : sgold_ima_queued() * block(ctx);
}

static size_t take_back(void *ctx, size_t max) {
	struct encoder *e = ctx;
	if (wireless_on())
		return 0;
	unsigned int n = sgold_ima_take_back(max / block(ctx) < PAST ? max / block(ctx) : PAST), step = e->step;

	if (!n)
		return 0;
	written -= n;
	*e = past[written % PAST];
	e->step = step;
	return n * block(ctx);
}

#ifdef FW89_BLUETOOTH
static uint32_t ahead_ms(void *ctx) {
	return wireless_on() ? wireless_ahead_ms() : queued(ctx) * 500u / 16000;
}

static bool full(void *ctx) {
	(void)ctx;
	return wireless_full();
}

static void report(void *ctx, const struct player_levels *lv) {
	(void)ctx;
	if (wireless_on())
		wireless_report(lv);
}

/* The only direct output here: a track's AAC frames as they are, to a sink that takes AAC. */
static int direct_start(void *ctx, unsigned int channels, uint16_t gain) {
	(void)ctx, (void)channels, (void)gain;
	return wireless_aac_start() ? 0 : -ENOTSUP;
}

static int direct_granule(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie,
        unsigned int *sent) {
	(void)ctx, (void)cookie, (void)sent;
	return wireless_write_aac(g);
}

static int direct_gain(void *ctx, uint16_t gain) {
	(void)ctx, (void)gain;
	return 0;
}

static bool direct_ready(void *ctx) {
	(void)ctx;
	return wireless_aac_limit() != 0;
}

static int direct_end(void *ctx) {
	(void)ctx;
	wireless_aac_end();
	return 0;
}

static size_t direct_left(void *ctx) {
	(void)ctx;
	wireless_goes_on();
	return 0;
}
#endif /* FW89_BLUETOOTH */

static int stop(void *ctx) {
	(void)ctx;
	if (wireless_on()) {
		wireless_stop();
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
		return 0;
	}
	int err = sgold_ima_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	struct sgold_ima_stats st;
	sgold_ima_stats(&st);
	/* The last buffer of a stop is always empty. */
	printf("audio: s66 stop %d, %u write errors, %u buffers, %u empty, lowest queue %u, longest wait %u us, peak %d\n",
	        err, write_errors, st.requests, st.empty, st.low, st.longest_us, peak);
	return err;
}

/* MIDI: the 0602's synth with the bank bundled into the image (platform/dsp/sgold_midi.c). */
static int midi_bank(void *ctx, struct midi_bank *bank) {
	(void)ctx;
	struct dsp_midi_bank b;
	int err = dsp_midi_bank(&b);
	if (err)
		return err;
	*bank = (struct midi_bank){.table = b.table, .words = b.table_words, .kind = MIDI_BANK_0602};
	return 0;
}

/* Step 2 is the PCM path's lowest gain, step 1 silence. */
static int midi_gain(void *ctx, unsigned int step, uint16_t gain_q15) {
	(void)ctx;
	uint32_t g = step <= 1 ? 0 : step == 2 ? (uint32_t)gain_q15 * lowest_gain >> 15 : gain_q15;
	return sgold_midi_gain((uint16_t)g);
}

static int midi_start(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame) {
	(void)ctx;
	if (output != AUDIOD_OUT_SPEAKER)
		return -ENOTSUP;
	if (!sgold_audio_has_speaker())
		return -ENODEV;
	int err = dsp_ready();
	if (err < 0)
		return err;
	/* The stock idles at 52 MHz while MIDI plays, as for PCM (doc/hw/sgold-s66-clocks.md). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	set_step(step);
	err = dsp_midi_start(AUDIO_SPEAKER, step, frame);
	printf("audio: s66 midi start %d\n", err);
	if (err)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	return err;
}

static int midi_write(void *ctx, const uint16_t *frame) {
	(void)ctx;
	return dsp_midi_write(frame);
}

static int midi_stop(void *ctx) {
	(void)ctx;
	int err = dsp_midi_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	printf("audio: s66 midi stop %d\n", err);
	return err;
}

static int key_click(void *ctx) {
	(void)ctx;
	return sgold_key_click();
}

static const struct player_out_ops ops = {
        .short_filter = true,
        .start = start,
        .block = block,
        .write = write_block,
        .volume = volume,
        .queued = queued,
        .take_back = take_back,
        .back_max = SGOLD_IMA_DEPTH * 640,
        .live = set_live,
        .stop = stop,
#ifdef FW89_BLUETOOTH
        .ahead_ms = ahead_ms,
        .full = full,
        .report = report,
        .local = wireless_local,
        .preferred_rate = wireless_rate,
        .digital_gain = wireless_gain,
        .aac_source = bt_aac_source,
        .aac_limit = wireless_aac_limit,
        .direct_start = direct_start,
        .direct_granule = direct_granule,
        .direct_gain = direct_gain,
        .direct_ready = direct_ready,
        .direct_end = direct_end,
        .direct_left = direct_left,
#endif
        .midi_bank = midi_bank,
        .midi_start = midi_start,
        .midi_write = midi_write,
        .midi_stop = midi_stop,
        .midi_gain = midi_gain,
        .key_click = key_click,
        .fixed_rate = 16000,
        .mono = true,
};

int audiod_platform_config(struct audiod_config *cfg) {
	struct dsp_midi_bank bank;
	int err = dsp_midi_bank(&bank);

	if (err)
		printf("audio: s66 no MIDI bank (%d)\n", err);
	*cfg = (struct audiod_config){
	        .out = &ops, .out_ctx = &speaker, .priorities = true,
	        .ring_ms = 500};
	const uint8_t *gain = NULL;
	steps = sgold_audio_steps(&gain);
	int16_t *db10 = cfg->step_db10[AUDIOD_OUT_SPEAKER];
	/* Steps below the speaker's own have its quietest's gain; audiod_gain() does the rest. */
	for (unsigned int s = 3; steps && s <= AUDIOD_STEPS; s++) {
		unsigned int own = s + steps > AUDIOD_STEPS ? s + steps - AUDIOD_STEPS - 1 : 0;
		db10[s] = (int16_t)(-15 * (gain[own] - gain[steps - 1]));
	}
	lowest_gain = (uint16_t)lround(32768 * pow(10, (-SPAN - db10[3]) / 200.0));
	db10[2] = -SPAN;
	return 0;
}
