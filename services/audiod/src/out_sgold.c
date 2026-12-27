/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' mono speaker via the stock 0602 DSP transport, and MIDI on the DSP's synth with the
 * Siemens bank (doc/audiod.md "MIDI"). */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <interf_dec.h>

#include <audiod/capture.h>
#include <audiod/pipeline.h>
#include <audiod/service.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../decoder/src/ima_tables.h"
#include "player.h"
#include "report.h"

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

static bool live;
static struct {
	struct sgold_ima_stats at;
	struct cpu_snapshot cpu;
	unsigned int quiet;
} meter;

enum { PACKET_MS = 20, LOW_MS = 100, QUIET_REPORTS = 6 };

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

static void meter_start(void) {
	char none[1];

	sgold_ima_low_reset();
	sgold_ima_stats(&meter.at);
	cpu_threads(none, sizeof(none));
	cpu_stats_snapshot(&meter.cpu);
}

/* As out_dsp.c's: a minute without a gap or a low queue is one line. */
static void report(void *ctx, const struct player_levels *lv) {
	struct sgold_ima_stats now;
	struct cpu_snapshot cpu;
	struct cpu_load load = {0};
	unsigned int quiet = meter.quiet;

	(void)ctx;
	sgold_ima_stats(&now);
	cpu_stats_snapshot(&cpu);
	cpu_load(&meter.cpu, &cpu, &load);
	uint32_t gaps = now.empty - meter.at.empty;
	uint32_t played = now.requests - meter.at.requests - gaps;
	uint32_t low_ms = now.low > SGOLD_IMA_DEPTH ? UINT32_MAX : now.low * PACKET_MS;

	if (!gaps && !lv->shorts && low_ms >= LOW_MS && quiet && quiet < QUIET_REPORTS) {
		meter_start();
		meter.quiet = quiet + 1;
		return;
	}
	report_local(lv, &(struct local_report){
	        .path = live ? "live" : "queue", .played_ms = played * PACKET_MS, .gaps = gaps,
	        .gap_ms = gaps * PACKET_MS, .low_ms = low_ms, .cpu = load.pct});
	report_threads();
	meter_start();
	meter.quiet = 1;
}

/* A video's or a game's sound, or a beep alone: 80 ms in the queue instead of 240. */
static void set_live(void *ctx, bool on) {
	(void)ctx;
	live = on;
}

static int start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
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
	sgold_ima_depth(live ? SGOLD_IMA_LIVE : SGOLD_IMA_DEPTH);
	meter_start();
	meter.at = (struct sgold_ima_stats){0};
	meter.quiet = 0;
	set_step(step);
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
	return sgold_ima_queued() * block(ctx);
}

static size_t take_back(void *ctx, size_t max) {
	struct encoder *e = ctx;
	unsigned int n = sgold_ima_take_back(max / block(ctx) < PAST ? max / block(ctx) : PAST), step = e->step;

	if (!n)
		return 0;
	written -= n;
	*e = past[written % PAST];
	e->step = step;
	return n * block(ctx);
}

static int stop(void *ctx) {
	(void)ctx;
	int err = sgold_ima_stop();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	struct sgold_ima_stats st;
	sgold_ima_stats(&st);
	/* The last buffer of a stop is always empty. */
	printf("audio: s66 stop %d, %u write errors, %u buffers, %u empty, longest wait %u us, peak %d\n",
	        err, write_errors, st.requests, st.empty, st.longest_us, peak);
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

#ifndef FW89_RAMBOOT
static int voice(void *ctx, const struct player_voice *v) {
	(void)ctx;
	int err = v->level ? dsp_ready() : 0;

	if (!err)
		err = audio_route_call(&(struct audio_call){.level = v->level,
		        .muted = v->muted,
		        .output = v->output == AUDIOD_OUT_SPEAKER   ? AUDIO_SPEAKER
		                  : v->output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET
		                                                    : AUDIO_EARPIECE});
	if (v->level)
		printf("audiod: call on the %s level %u%s: %d\n",
		        v->output == AUDIOD_OUT_SPEAKER ? "loudspeaker" : "earpiece", v->level,
		        v->muted ? " muted" : "", err);
	else
		printf("audiod: handset call off %d\n", err);
	return err;
}
#endif

#define MIC_SILENT_MS 2000 /* a frame comes every 20 ms */

/* The DSP records AMR at 8 kHz (platform/dsp/sgold_mic.c); its frames are decoded here. */
static struct mic {
	void *amr; /* the decoder; NULL: the frames themselves are wanted */
	struct audiod_resampler up;
	bool resample;
	uint32_t silent_ms; /* without a frame */
	int16_t narrow[DSP_MIC_AMR_SAMPLES], wide[2 * 2 * DSP_MIC_AMR_SAMPLES];
} *mic;

static void capture_free(void) {
	if (mic && mic->amr)
		Decoder_Interface_exit(mic->amr);
	if (mic && mic->resample)
		audiod_resampler_free(&mic->up);
	free(mic);
	mic = NULL;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
}

static int capture_start(void *ctx, unsigned int rate, unsigned int output) {
	(void)ctx;
	(void)output;
	const bool frames = rate == AUDIOD_CAPTURE_AMR;
	if (!frames && rate != DSP_MIC_NARROW && rate != DSP_MIC_WIDE)
		return -ENOTSUP;
	int err = dsp_ready();
	if (err)
		return err;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	mic = calloc(1, sizeof(*mic));
	if (mic && !frames)
		mic->amr = Decoder_Interface_init();
	err = mic && (frames || mic->amr) ? 0 : -ENOMEM;
	if (!err && rate == DSP_MIC_WIDE) {
		err = audiod_resampler_init(&mic->up, DSP_MIC_NARROW, 1, rate);
		mic->resample = !err;
	}
	if (!err)
		err = dsp_mic_start(DSP_MIC_NARROW, AUDIO_SPEAKER);
	if (err)
		capture_free();
	return err;
}

static int capture_read(void *ctx, int16_t *pcm, size_t cap, uint64_t *t_us, unsigned int timeout_ms) {
	(void)ctx;
	uint16_t frame[DSP_MIC_AMR_WORDS];
	uint32_t age = 0;
	int n = dsp_mic_read_amr(frame, &age, timeout_ms);

	/* The stock waits for a frame without end. */
	mic->silent_ms = n == -ETIMEDOUT ? mic->silent_ms + timeout_ms : 0;
	if (mic->silent_ms >= MIC_SILENT_MS) {
		printf("audio: s66 no microphone frame in %u ms\n", (unsigned int)mic->silent_ms);
		return -EIO;
	}
	if (n < 0)
		return n;
	size_t samples = DSP_MIC_AMR_SAMPLES;
	if (mic->amr)
		Decoder_Interface_Decode(mic->amr, (const unsigned char *)frame, mic->narrow, 0);
	if (!mic->amr) {
		samples = cap < AUDIOD_CAPTURE_AMR_WORDS ? cap : AUDIOD_CAPTURE_AMR_WORDS;
		memcpy(pcm, frame, samples * sizeof(*pcm));
	} else if (mic->resample) {
		samples = audiod_resample(&mic->up, mic->narrow, samples, mic->wide, 2 * DSP_MIC_AMR_SAMPLES);
		samples = samples < cap ? samples : cap;
		for (size_t i = 0; i < samples; i++)
			pcm[i] = mic->wide[2 * i];
	} else {
		samples = samples < cap ? samples : cap;
		memcpy(pcm, mic->narrow, samples * sizeof(*pcm));
	}
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	*t_us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u - age;
	return (int)samples;
}

static int capture_stop(void *ctx) {
	(void)ctx;
	int err = dsp_mic_stop();
	capture_free();
	return err;
}

static const struct player_out_ops ops = {
        .start = start,
        .block = block,
        .write = write_block,
        .volume = volume,
        .queued = queued,
        .take_back = take_back,
        .back_max = SGOLD_IMA_DEPTH * 640,
        .live = set_live,
        .report = report,
        .stop = stop,
        .midi_bank = midi_bank,
        .midi_start = midi_start,
        .midi_write = midi_write,
        .midi_stop = midi_stop,
        .midi_gain = midi_gain,
        .key_click = key_click,
#ifndef FW89_RAMBOOT
        .voice = voice,
        .call_levels = AUDIO_CALL_LEVELS_SGOLD,
#endif
        .fixed_rate = 16000,
        .mono = true,
        .stack = 8192, /* the AMR decoder */
        .capture_start = capture_start,
        .capture_read = capture_read,
        .capture_stop = capture_stop,
        .capture_amr = true,
};

int audiod_platform_config(struct audiod_config *cfg) {
	struct dsp_midi_bank bank;
	int err = dsp_midi_bank(&bank);

	if (err)
		printf("audio: s66 no MIDI bank (%d)\n", err);
	*cfg = (struct audiod_config){
	        .out = &ops, .out_ctx = &speaker, .priorities = true,
	        .ring_ms = 500};
#ifndef FW89_RAMBOOT
	cfg->call_volume = audio_route_call_default();
#endif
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
