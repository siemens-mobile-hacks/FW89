/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' mono speaker and wired headset via the stock 0602 DSP transport, a wireless sink
 * (wireless.h), and MIDI on the DSP's synth with the Siemens bank (doc/audiod.md "MIDI"). */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <interf_dec.h>

#include <audiod/pipeline.h>
#include <audiod/service.h>
#ifdef FW89_BLUETOOTH
#include <bluetooth/audio.h>
#endif
#include <platform/accessory.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "../decoder/src/ima_tables.h"
#include "player.h"
#include "report.h"
#include "tones.h"
#include "wireless.h"

struct encoder {
	int predictor;
	int index;
	unsigned int output, step;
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

/* audiod's last `steps` steps are the output's own, which the stock uses. Below the quietest of them
 * the rest is digital, down to step 2, SPAN below the loudest. */
#define SPAN 482 /* tenths of a dB: 1/256 */
static struct {
	unsigned int steps;
	uint16_t lowest_gain; /* Q15, step 2's */
} own[2];
static bool rings;

static void set_output(unsigned int output) {
	sgold_audio_output(output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER, rings);
}

static int set_step(unsigned int output, unsigned int step) {
	const unsigned int steps = own[output].steps;

	return sgold_audio_step(steps && step + steps > AUDIOD_STEPS ? step + steps - AUDIOD_STEPS - 1 : 0);
}

static bool present(unsigned int output) {
	return output == AUDIOD_OUT_HEADSET ? own[output].steps > 0 : sgold_audio_has_speaker();
}

/* A ringtone's or an alarm's sound from the next start on. */
static void ringing(void *ctx, bool on) {
	(void)ctx;
	rings = on;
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

/* Boots the DSP where nobody has, and again after a hang. */
static int dsp_ready(void) {
	const int err = dsp_init();

	if (err < 0)
		printf("audio: dsp start %d\n", err);
	return err;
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
	if (wireless_on()) {
		wireless_report(lv);
		return;
	}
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
	int sink = wireless_start(rate, live);
	if (sink > 0)
		cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	if (sink)
		return sink < 0 ? sink : 0;
	if (rate != 16000 || output > AUDIOD_OUT_HEADSET)
		return -ENOTSUP;
	if (!present(output))
		return -ENODEV;
	int ready = dsp_ready();
	if (ready < 0)
		return ready;
	struct encoder *e = ctx;
	memset(e, 0, sizeof(*e));
	e->output = output;
	e->step = step;
	e->saved = 4;
	write_errors = 0;
	peak = 0;
	sgold_ima_depth(live ? SGOLD_IMA_LIVE : SGOLD_IMA_DEPTH);
	meter_start();
	meter.at = (struct sgold_ima_stats){0};
	meter.quiet = 0;
	set_output(output);
	set_step(output, step);
	/* The stock idles at 52 MHz, not 26, while it plays (doc/hw/sgold-s66-clocks.md). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	printf("audio: s66 start rate=%u step=%u%s\n", rate, step,
	        output == AUDIOD_OUT_HEADSET ? " headset" : "");
	return 0;
}

static size_t block(void *ctx) {
	(void)ctx;
	return wireless_on() ? wireless_block() : 640;
}

static int volume(void *ctx, unsigned int step) {
	struct encoder *e = ctx;

	e->step = step;
	if (wireless_on())
		return 0;
	printf("audio: s66 volume step=%u\n", step);
	return set_step(e->output, step);
}

static int downmix(const struct encoder *e, const int16_t *samples) {
	int mono = (samples[0] + samples[1]) / 2;
	if (e->step <= 2)
		return e->step == 2 ? mono * own[e->output].lowest_gain / 32768 : 0;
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
static int midi_gain(void *ctx, unsigned int output, unsigned int step, uint16_t gain_q15) {
	(void)ctx;
	uint32_t g = step <= 1 ? 0 : step == 2 ? (uint32_t)gain_q15 * own[output].lowest_gain >> 15 : gain_q15;
	return sgold_midi_gain((uint16_t)g);
}

static int midi_start(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame) {
	if (output > AUDIOD_OUT_HEADSET)
		return -ENOTSUP;
	if (!present(output))
		return -ENODEV;
	int err = dsp_ready();
	if (err < 0)
		return err;
	/* The stock idles at 52 MHz while MIDI plays, as for PCM (doc/hw/sgold-s66-clocks.md). */
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	((struct encoder *)ctx)->output = output;
	set_output(output);
	set_step(output, step);
	err = dsp_midi_start(output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER, step, frame);
	printf("audio: s66 midi start %d%s\n", err, output == AUDIOD_OUT_HEADSET ? " headset" : "");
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
#define MIC_FIRST_MS  400  /* without one from FW89's recorder: the mask ROM's takes over */
#define MIC_PACE_MS   400  /* of frames, to see at which rate the converter really runs */

/* FW89's recorder in the DSP gives the converter's samples (platform/dsp/sgold_mic.c). It and 16 kHz have
 * no example in the stocks, so both have a way back: the mask ROM's AMR recorder, decoded here, and
 * samples at 8 kHz, both brought to the rate that was asked for. */
static struct mic {
	unsigned int rate; /* wanted */
	void *amr;         /* the decoder while the mask ROM records */
	struct audiod_resampler up;
	bool resample, paced, heard;
	uint32_t silent_ms; /* without a frame */
	uint32_t samples;   /* since first_us */
	uint64_t first_us;
	/* Whether a 16 kHz recording holds more than 8 kHz do, for a tester's log: the energy, that of what is
	 * above 4 kHz, and the steps from even to odd samples and from odd to even. */
	uint64_t energy, high, steps[2];
	int16_t last[6];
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

static int resample_from_narrow(void) {
	int err = mic->rate == DSP_MIC_NARROW || mic->resample
	                  ? 0
	                  : audiod_resampler_init(&mic->up, DSP_MIC_NARROW, 1, mic->rate);
	mic->resample |= !err && mic->rate != DSP_MIC_NARROW;
	return err;
}

static enum audio_output mic_input;

static int capture_start_amr(void) {
	mic->amr = Decoder_Interface_init();
	int err = mic->amr ? resample_from_narrow() : -ENOMEM;
	return err ? err : dsp_mic_start(DSP_MIC_AMR, mic_input);
}

static int capture_start(void *ctx, unsigned int rate, unsigned int output) {
	(void)ctx;
	mic_input = output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER;
	if (rate != DSP_MIC_NARROW && rate != DSP_MIC_WIDE)
		return -ENOTSUP;
	int err = dsp_ready();
	if (err)
		return err;
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	mic = calloc(1, sizeof(*mic));
	if (mic) {
		mic->rate = rate;
		mic->paced = rate == DSP_MIC_NARROW;
	}
	err = mic ? dsp_mic_start(rate, mic_input) : -ENOMEM;
	/* Its commands may be the first that a hung DSP leaves unanswered. */
	if (err && err != -ENOMEM && err != -EBUSY && dsp_check() == 0)
		err = dsp_mic_start(rate, mic_input);
	if (err && err != -ENOMEM && err != -EBUSY) {
		printf("audio: s66 PCM recorder %d, recording AMR\n", err);
		err = capture_start_amr();
	}
	if (err)
		capture_free();
	return err;
}

/* A converter that stayed at 8 kHz gives half the samples in the time. */
static int check_pace(unsigned int n, uint64_t now) {
	mic->samples += mic->first_us ? n : 0;
	mic->first_us = mic->first_us ? mic->first_us : now;
	const uint32_t ms = (uint32_t)((now - mic->first_us) / 1000u);

	if (ms < MIC_PACE_MS)
		return 0;
	const uint32_t hz = mic->samples * 1000u / ms;

	mic->paced = true;
	printf("audio: s66 microphone at %u Hz\n", (unsigned int)hz);
	return hz < (DSP_MIC_NARROW + DSP_MIC_WIDE) / 2 ? resample_from_narrow() : 0;
}

static void measure(const int16_t *pcm, unsigned int n) {
	int16_t x[6 + 2 * DSP_MIC_AMR_SAMPLES];

	memcpy(x, mic->last, sizeof(mic->last));
	memcpy(x + 6, pcm, n * sizeof(*pcm));
	for (unsigned int i = 0; i < n; i++) {
		const int16_t *w = x + i;
		const int32_t high = (16 * w[3] - 9 * (w[2] + w[4]) + w[0] + w[6]) / 32; /* half-band */
		mic->energy += (uint64_t)((int64_t)w[3] * w[3]);
		mic->high += (uint64_t)((int64_t)high * high);
		mic->steps[i & 1] += (uint64_t)abs(w[6] - w[5]);
	}
	memcpy(mic->last, x + n, sizeof(mic->last));
}

static void say_measured(void) {
	const uint64_t moved = mic->steps[0] + mic->steps[1];

	if (mic->energy && moved)
		printf("audio: s66 microphone above 4 kHz %d dB, steps %u:%u\n",
		        (int)(10 * log10((double)(mic->high + 1) / (double)mic->energy)),
		        (unsigned int)(mic->steps[1] * 100 / moved), (unsigned int)(mic->steps[0] * 100 / moved));
}

static int no_frame(int err, unsigned int timeout_ms) {
	/* The stock waits for a frame without end. */
	mic->silent_ms = err == -ETIMEDOUT ? mic->silent_ms + timeout_ms : 0;
	if (!mic->amr && !mic->heard && mic->silent_ms >= MIC_FIRST_MS) {
		printf("audio: s66 no PCM frame in %u ms, recording AMR\n", (unsigned int)mic->silent_ms);
		mic->silent_ms = 0;
		dsp_check();
		dsp_mic_stop();
		err = capture_start_amr();
		return err ? err : -ETIMEDOUT;
	}
	if (mic->silent_ms >= MIC_SILENT_MS) {
		printf("audio: s66 no microphone frame in %u ms\n", (unsigned int)mic->silent_ms);
		dsp_check();
		return -EIO;
	}
	return err;
}

/* A block is two of the DSP's frames at 16 kHz. */
static int read_pcm(int16_t *pcm, size_t cap, uint32_t *age, unsigned int timeout_ms) {
	int n = dsp_mic_read(pcm, cap, age, timeout_ms);

	for (int more = 1; n > 0 && more > 0 && (size_t)n < cap;) {
		more = dsp_mic_read(pcm + n, cap - (size_t)n, age, 20);
		n += more > 0 ? more : 0;
	}
	return n;
}

static int capture_read(void *ctx, int16_t *pcm, size_t cap, uint64_t *t_us, unsigned int timeout_ms) {
	(void)ctx;
	uint32_t age = 0;
	struct timespec ts;
	int n;

	if (mic->amr) {
		uint16_t frame[DSP_MIC_AMR_WORDS];
		n = dsp_mic_read_amr(frame, &age, timeout_ms);
		if (n > 0) {
			Decoder_Interface_Decode(mic->amr, (const unsigned char *)frame, mic->narrow, 0);
			n = DSP_MIC_AMR_SAMPLES;
		}
	} else if (mic->resample) {
		n = dsp_mic_read(mic->narrow, DSP_MIC_AMR_SAMPLES, &age, timeout_ms);
	} else {
		n = read_pcm(pcm, cap, &age, timeout_ms);
	}
	if (n < 0)
		return no_frame(n, timeout_ms);
	mic->silent_ms = 0;
	mic->heard = true;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	*t_us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u - age;
	if (mic->resample) {
		size_t samples = audiod_resample(
		        &mic->up, mic->narrow, (size_t)n, mic->wide, 2 * DSP_MIC_AMR_SAMPLES);
		samples = samples < cap ? samples : cap;
		for (size_t i = 0; i < samples; i++)
			pcm[i] = mic->wide[2 * i];
		return (int)samples;
	}
	if (mic->amr) {
		n = (size_t)n < cap ? n : (int)cap;
		memcpy(pcm, mic->narrow, (size_t)n * sizeof(*pcm));
	}
	if (mic->rate == DSP_MIC_WIDE)
		measure(pcm, (unsigned int)n);
	const int err = mic->paced ? 0 : check_pace((unsigned int)n, *t_us);
	return err ? err : n;
}

static int capture_stop(void *ctx) {
	(void)ctx;
	int err = dsp_mic_stop();
	say_measured();
	capture_free();
	return err;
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
        .ringing = ringing,
        .tone = tones_play,
        .tone_active = tones_active,
        .stock_tone = tones_stock,
        .report = report,
        .stop = stop,
#ifdef FW89_BLUETOOTH
        .ahead_ms = ahead_ms,
        .full = full,
        .wireless_start = wireless_start_only,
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
        .history = wireless_history,
#endif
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
};

static int detect(void *ctx) {
	(void)ctx;
	if (accessory_detect() != ACCESSORY_HEADSET)
		return AUDIOD_OUT_SPEAKER;
	audio_route_headset(accessory_headset_type() == ACCESSORY_MONO_HEADSET ? AUDIO_HEADSET_MONO
	                                                                      : AUDIO_HEADSET_STEREO);
	return AUDIOD_OUT_HEADSET;
}

static enum audiod_headset headset(void *ctx) {
	(void)ctx;
	switch (accessory_headset()) {
		case ACCESSORY_HEADSET_IN:
			return AUDIOD_HEADSET_IN;
		case ACCESSORY_HEADSET_PRESSED:
			return AUDIOD_HEADSET_PRESSED;
		default:
			return AUDIOD_HEADSET_GONE;
	}
}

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
	cfg->call_tone_level = 2; /* doc/hw/srt.md fact C8 */
#endif
	cfg->accessory = detect;
	cfg->headset = headset;
	for (unsigned int out = AUDIOD_OUT_SPEAKER; out <= AUDIOD_OUT_HEADSET; out++) {
		const uint8_t *gain = NULL;
		int16_t *db10 = cfg->step_db10[out];
		const unsigned int steps =
		        out == AUDIOD_OUT_HEADSET ? sgold_headset_steps(&gain) : sgold_audio_steps(&gain);

		/* Steps below the output's own have its quietest's gain; audiod_gain() does the rest. */
		for (unsigned int s = 3; steps && s <= AUDIOD_STEPS; s++) {
			unsigned int at = s + steps > AUDIOD_STEPS ? s + steps - AUDIOD_STEPS - 1 : 0;
			db10[s] = (int16_t)(-15 * (gain[at] - gain[steps - 1]));
		}
		own[out].steps = steps;
		own[out].lowest_gain = (uint16_t)lround(32768 * pow(10, (-SPAN - db10[3]) / 200.0));
		db10[2] = -SPAN;
	}
	return 0;
}
