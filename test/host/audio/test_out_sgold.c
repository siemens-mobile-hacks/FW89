/* SPDX-License-Identifier: MIT */
/* The S65's and S66's output (out_sgold.c): packets that come back out of the queue are encoded again
 * to the same words, so nothing is heard of it. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <audiod/service.h>
#include <platform/accessory.h>
#include <platform/audio_route.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "player.h"
#include "report.h"
#include "tones.h"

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
static struct sgold_ima_stats dsp = {.low = UINT_MAX};
void sgold_ima_stats(struct sgold_ima_stats *out) { *out = dsp; }
void sgold_ima_low_reset(void) { dsp.low = UINT_MAX; }
static unsigned int depth;
void sgold_ima_depth(unsigned int n) { depth = n; }
void cpu_threads(char *out, size_t size) { (void)size; *out = 0; }
void cpu_stats_snapshot(struct cpu_snapshot *out) { memset(out, 0, sizeof(*out)); }
bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *l) { (void)a, (void)b, (void)l; return true; }
static struct local_report line_of;
static unsigned int lines;
void report_local(const struct player_levels *lv, const struct local_report *r) { (void)lv; line_of = *r; lines++; }
void report_threads(void) {}
static unsigned int midi_q15;
int sgold_midi_gain(uint16_t q15) { midi_q15 = q15; return 0; }
int sgold_key_click(void) { return 0; }
int dsp_midi_bank(struct dsp_midi_bank *bank) { (void)bank; return -1; }
static enum audio_output midi_to;
int dsp_midi_start(enum audio_output o, unsigned int step, const uint16_t *f) { (void)step, (void)f; midi_to = o; return 0; }
int dsp_midi_write(const uint16_t *f) { (void)f; return 0; }
int dsp_midi_stop(void) { return 0; }
void cpu_request(enum cpu_client client, enum cpu_level level) { (void)client, (void)level; }

static struct audio_call call;
static int call_ret;
int audio_route_call(const struct audio_call *c) { call = *c; return call_ret; }
unsigned int audio_route_call_default(void) { return 3; }

int tones_play(void *ctx, const struct player_tone *t) { (void)ctx, (void)t; return 0; }
bool tones_active(void *ctx) { (void)ctx; return false; }
int tones_stock(unsigned int n, const uint8_t **d, size_t *s) { (void)n, (void)d, (void)s; return -ENOENT; }

static bool has_speaker = true;
bool sgold_audio_has_speaker(void) { return has_speaker; }

static const uint8_t gain[] = {0x8f, 0x8b, 0x87, 0x83};
static unsigned int amplifier = 99;
unsigned int sgold_audio_steps(const uint8_t **codes) {
	*codes = gain;
	return 4;
}
static const uint8_t headset_gain[] = {0xa8, 0xa2, 0x9c};
static unsigned int headset_steps = 3;
unsigned int sgold_headset_steps(const uint8_t **codes) {
	*codes = headset_gain;
	return headset_steps;
}
static enum audio_output wire;
static bool ringing;
void sgold_audio_output(enum audio_output output, bool rings) {
	wire = output;
	ringing = rings;
}
static enum accessory_kind plugged;
static enum accessory_headset_type plugged_type;
static enum accessory_headset plugged_now;
static enum audio_headset route_type = AUDIO_HEADSET_STEREO;
enum accessory_kind accessory_detect(void) { return plugged; }
enum accessory_headset_type accessory_headset_type(void) { return plugged_type; }
enum accessory_headset accessory_headset(void) { return plugged_now; }
void audio_route_headset(enum audio_headset which) { route_type = which; }

int sgold_audio_step(unsigned int step) {
	assert(step < (wire == AUDIO_HEADSET ? 3 : 4));
	amplifier = step;
	return 0;
}

/* The amplifier's and the digital gain together fall evenly over the volume's levels, and only the
 * top level is the amplifier's loudest without a digital gain. */
static void test_volume(const struct audiod_config *cfg, unsigned int output) {
	const struct player_out_ops *out = cfg->out;
	const uint8_t *codes = output == AUDIOD_OUT_HEADSET ? headset_gain : gain;
	const unsigned int top = output == AUDIOD_OUT_HEADSET ? 2 : 3;
	double last = 1;

	assert(!out->start(cfg->out_ctx, 16000, output, 9) && amplifier == 0);

	for (unsigned int level = 20; level; level--) {
		struct audiod_volume v;
		audiod_volume_map(cfg->step_db10[output], level, &v);
		assert(!out->volume(cfg->out_ctx, v.step));
		midi_q15 = 0;
		assert(!out->midi_gain(cfg->out_ctx, output, v.step, v.gain));
		double db = 20 * log10(midi_q15 / 32768.) - 1.5 * (codes[amplifier] - codes[top]);
		assert(fabs(db + 48.2 * (20 - level) / 19) < .3 && db < last);
		assert(level < 20 || (amplifier == top && midi_q15 == 32768));
		/* The amplifier does what it can: less than a step is left while it isn't at its quietest. */
		assert(!amplifier || midi_q15 > 32768 * pow(10, -1.5 * (codes[0] - codes[1]) / 20) * .99);
		last = db;
	}
	assert(!out->start(cfg->out_ctx, 16000, output, 14) && amplifier == top - 2);
	assert(!out->midi_start(cfg->out_ctx, output, 9, NULL) && amplifier == 0);
	const enum audio_output want = output == AUDIOD_OUT_HEADSET ? AUDIO_HEADSET : AUDIO_SPEAKER;
	assert(wire == want && midi_to == want);
}

/* What is plugged in, its button, and the fade-in of what rings. */
static void test_headset(const struct audiod_config *cfg) {
	const struct player_out_ops *out = cfg->out;

	assert(cfg->accessory(NULL) == AUDIOD_OUT_SPEAKER);
	plugged = ACCESSORY_OTHER;
	assert(cfg->accessory(NULL) == AUDIOD_OUT_SPEAKER && route_type == AUDIO_HEADSET_STEREO);
	plugged = ACCESSORY_HEADSET;
	plugged_type = ACCESSORY_MONO_HEADSET;
	assert(cfg->accessory(NULL) == AUDIOD_OUT_HEADSET && route_type == AUDIO_HEADSET_MONO);
	plugged_type = ACCESSORY_STEREO_HEADSET;
	assert(cfg->accessory(NULL) == AUDIOD_OUT_HEADSET && route_type == AUDIO_HEADSET_STEREO);
	assert(cfg->headset(NULL) == AUDIOD_HEADSET_GONE);
	plugged_now = ACCESSORY_HEADSET_IN;
	assert(cfg->headset(NULL) == AUDIOD_HEADSET_IN);
	plugged_now = ACCESSORY_HEADSET_PRESSED;
	assert(cfg->headset(NULL) == AUDIOD_HEADSET_PRESSED);

	assert(!out->start(cfg->out_ctx, 16000, AUDIOD_OUT_HEADSET, 9) && !ringing);
	out->ringing(cfg->out_ctx, true);
	assert(!out->start(cfg->out_ctx, 16000, AUDIOD_OUT_HEADSET, 9) && ringing);
	out->ringing(cfg->out_ctx, false);
	assert(!out->midi_start(cfg->out_ctx, AUDIOD_OUT_HEADSET, 9, NULL) && !ringing);
	assert(out->start(cfg->out_ctx, 16000, AUDIOD_OUT_EARPIECE, 9) == -ENOTSUP);
}

/* A video's sound waits in a short queue; each report covers the time since the one before, and good
 * ones are gathered to one a minute. */
static void test_report(const struct audiod_config *cfg) {
	const struct player_out_ops *out = cfg->out;
	struct player_levels lv = {.ms = 10000};

	out->live(cfg->out_ctx, true);
	assert(!out->start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER, AUDIOD_STEPS) && depth == SGOLD_IMA_LIVE);
	out->live(cfg->out_ctx, false);
	assert(!out->start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER, AUDIOD_STEPS) && depth == SGOLD_IMA_DEPTH);

	dsp = (struct sgold_ima_stats){.requests = 500, .empty = 3, .low = 2};
	out->report(cfg->out_ctx, &lv);
	assert(lines == 1 && !strcmp(line_of.path, "queue") && line_of.gaps == 3 && line_of.gap_ms == 60);
	assert(line_of.played_ms == 497 * 20 && line_of.low_ms == 40);
	for (unsigned int i = 1; i <= 6; i++) {
		dsp.requests += 500;
		dsp.low = 11;
		out->report(cfg->out_ctx, &lv);
		assert(lines == (i < 6 ? 1 : 2));
	}
	assert(!line_of.gaps && line_of.played_ms == 10000 && line_of.low_ms == 220);
	dsp.requests += 500; /* never full since the last line */
	dsp.empty++;
	out->report(cfg->out_ctx, &lv);
	assert(lines == 3 && line_of.gaps == 1 && line_of.low_ms == UINT32_MAX);
}

/* The microphone: FW89's PCM recorder at the rate asked for, else the mask ROM's AMR one. */
static int pcm_start, amr_start, frames, amr_frames, mic_stops;
static unsigned int recording; /* the rate, 0: no recorder runs */
static bool slow;              /* a converter that stays at 8 kHz */
static double tone_hz;         /* what the microphone hears */
static bool doubled;           /* by a converter that stays at 8 kHz on a line at 16 */
static unsigned int at;
static struct timespec clock_at;

/* Only the frames move it. */
int clock_gettime(clockid_t id, struct timespec *ts) {
	(void)id;
	*ts = clock_at;
	return 0;
}
static void pass(unsigned int ms) {
	const uint64_t ns = (uint64_t)clock_at.tv_nsec + ms * 1000000u;
	clock_at.tv_sec += (time_t)(ns / 1000000000u);
	clock_at.tv_nsec = (long)(ns % 1000000000u);
}
static unsigned int dsp_checks;
static bool hung; /* until it is asked: then it is restarted */
int dsp_init(void) { return 0; }
int dsp_check(void) {
	dsp_checks++;
	if (hung)
		pcm_start = 0;
	hung = false;
	return 0;
}
static enum audio_output mic;
int dsp_mic_start(unsigned int rate, enum audio_output input) {
	const int err = rate == DSP_MIC_AMR ? amr_start : pcm_start;
	mic = input;
	assert(!recording);
	recording = err ? 0 : rate;
	return err;
}
int dsp_mic_read(int16_t *pcm, size_t cap, uint32_t *age_us, unsigned int timeout_ms) {
	assert(recording == 8000 || recording == 16000);
	assert(cap >= 160);
	if (!frames)
		return pass(timeout_ms), -ETIMEDOUT;
	frames--;
	pass(recording == 8000 || slow ? 20 : 10);
	for (int i = 0; i < 160; i++, at++) {
		const unsigned int n = doubled ? at / 2 : at;
		pcm[i] = tone_hz ? (int16_t)(9000 * sin(2 * acos(-1) * tone_hz * n / (doubled ? 8000. : 16000.))) : 1000;
	}
	*age_us = 0;
	return 160;
}
int dsp_mic_read_amr(uint16_t frame[DSP_MIC_AMR_WORDS], uint32_t *age_us, unsigned int timeout_ms) {
	assert(recording == DSP_MIC_AMR);
	if (!amr_frames)
		return pass(timeout_ms), -ETIMEDOUT;
	amr_frames--;
	pass(20);
	memset(frame, 0, DSP_MIC_AMR_WORDS * 2);
	frame[0] = 0x3c; /* 12.2 kbit/s */
	*age_us = 5000;
	return DSP_MIC_AMR_WORDS;
}
int dsp_mic_stop(void) {
	assert(recording);
	recording = 0;
	mic_stops++;
	return 0;
}

/* Everything that's there, and its samples per second of the frames' time. */
static unsigned int record(const struct audiod_config *cfg, unsigned int rate, int *left) {
	int16_t pcm[320];
	const time_t s = clock_at.tv_sec;
	const long ns = clock_at.tv_nsec;
	uint64_t t = 0, last = 0;
	unsigned int total = 0;

	while (*left) {
		int n = cfg->out->capture_read(cfg->out_ctx, pcm, rate / 50, &t, 100);
		assert(n > 0 && n <= (int)rate / 50 && t >= last);
		last = t;
		total += (unsigned int)n;
	}
	return (unsigned int)(total * 1000ull /
	                      (uint64_t)((clock_at.tv_sec - s) * 1000 + (clock_at.tv_nsec - ns) / 1000000));
}

/* The log's line on a recording at 16 kHz. */
static void measured(const struct audiod_config *cfg, double hz, bool twice, int *db, unsigned int steps[2]) {
	const int out = dup(1);
	FILE *log = tmpfile();
	char text[160];
	bool found = false;

	assert(out >= 0 && log);
	fflush(stdout);
	dup2(fileno(log), 1);
	tone_hz = hz;
	doubled = twice;
	at = 0;
	assert(!cfg->out->capture_start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER));
	frames = 100;
	record(cfg, 16000, &frames);
	assert(!cfg->out->capture_stop(cfg->out_ctx));
	fflush(stdout);
	dup2(out, 1);
	close(out);
	rewind(log);
	while (fgets(text, sizeof(text), log))
		found |= sscanf(text, "audio: s66 microphone above 4 kHz %d dB, steps %u:%u", db, &steps[0],
		                 &steps[1]) == 3;
	fclose(log);
	assert(found);
	tone_hz = 0;
	doubled = false;
}

/* A DSP that hung: the recording's start finds out and is made again, in PCM. */
static void test_hung(const struct audiod_config *cfg) {
	const unsigned int checks = dsp_checks;

	hung = true;
	pcm_start = -ETIMEDOUT;
	assert(!cfg->out->capture_start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER));
	assert(recording == 16000 && dsp_checks == checks + 1);
	frames = 5;
	record(cfg, 16000, &frames);
	/* And in a recording: after 2 s without a frame it ends, the DSP having been asked. */
	int16_t pcm[320];
	uint64_t t;
	int ret = -ETIMEDOUT;
	for (int i = 0; i < 100 && ret == -ETIMEDOUT; i++)
		ret = cfg->out->capture_read(cfg->out_ctx, pcm, 320, &t, 50);
	assert(ret == -EIO && dsp_checks == checks + 2);
	assert(!cfg->out->capture_stop(cfg->out_ctx));
}

static void test_measure(const struct audiod_config *cfg) {
	int db;
	unsigned int steps[2];

	measured(cfg, 6000, false, &db, steps);
	assert(db >= -2 && steps[0] > 45 && steps[0] < 55);
	measured(cfg, 1000, false, &db, steps);
	assert(db < -40 && steps[0] > 45 && steps[0] < 55);
	measured(cfg, 1000, true, &db, steps);
	assert(steps[0] == 0 && steps[1] == 100);
}

static void test_capture(const struct audiod_config *cfg) {
	const struct player_out_ops *out = cfg->out;
	int16_t pcm[320];
	uint64_t t = 0;

	pass(1000);
	assert(out->capture_start(cfg->out_ctx, 44100, AUDIOD_OUT_SPEAKER) == -ENOTSUP);
	pcm_start = amr_start = -EIO;
	assert(out->capture_start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER) == -EIO);
	pcm_start = -EBUSY; /* something plays */
	amr_start = 0;
	assert(out->capture_start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER) == -EBUSY && !recording);
	pcm_start = 0;

	for (unsigned int rate = 8000; rate <= 16000; rate += 8000) {
		assert(!out->capture_start(cfg->out_ctx, rate, AUDIOD_OUT_SPEAKER) && recording == rate);
		frames = 100;
		assert(out->capture_read(cfg->out_ctx, pcm, rate / 50, &t, 100) == (int)rate / 50 && pcm[0] == 1000);
		assert(record(cfg, rate, &frames) == rate);
		assert(out->capture_read(cfg->out_ctx, pcm, rate / 50, &t, 100) == -ETIMEDOUT);
		assert(!out->capture_stop(cfg->out_ctx) && !recording);

		/* The routine doesn't get into the DSP, or gives nothing. */
		for (int silent = 0; silent < 2; silent++) {
			pcm_start = silent ? 0 : -EADDRINUSE;
			assert(!out->capture_start(cfg->out_ctx, rate, AUDIOD_OUT_SPEAKER));
			for (int i = 0; silent && i < 4; i++) {
				assert(recording == rate);
				assert(out->capture_read(cfg->out_ctx, pcm, rate / 50, &t, 100) == -ETIMEDOUT);
			}
			assert(recording == DSP_MIC_AMR);
			amr_frames = 100;
			const unsigned int got = record(cfg, rate, &amr_frames);
			assert(got > rate * 98 / 100 && got <= rate);
			assert(!out->capture_stop(cfg->out_ctx) && !recording);
		}
	}
	/* The headset's, also when the AMR recorder takes over. */
	pcm_start = -EADDRINUSE;
	assert(!out->capture_start(cfg->out_ctx, 8000, AUDIOD_OUT_HEADSET) && mic == AUDIO_HEADSET);
	assert(recording == DSP_MIC_AMR && !out->capture_stop(cfg->out_ctx));
	pcm_start = 0;
	/* Neither recorder. */
	assert(!out->capture_start(cfg->out_ctx, 8000, AUDIOD_OUT_SPEAKER) && mic == AUDIO_SPEAKER);
	amr_start = -EIO;
	for (int i = 0; i < 4; i++)
		assert(out->capture_read(cfg->out_ctx, pcm, 160, &t, 100) == (i < 3 ? -ETIMEDOUT : -EIO));
	amr_start = 0;
	recording = 8000; /* the caller's stop finds nothing to stop */
	out->capture_stop(cfg->out_ctx);
	/* A headset plugged in, whose microphone doesn't start: the player stops the capture twice. */
	assert(!out->capture_start(cfg->out_ctx, 8000, AUDIOD_OUT_SPEAKER) && !out->capture_stop(cfg->out_ctx));
	pcm_start = amr_start = -EIO;
	assert(out->capture_start(cfg->out_ctx, 8000, AUDIOD_OUT_HEADSET) == -EIO);
	pcm_start = amr_start = 0;
	recording = 8000;
	out->capture_stop(cfg->out_ctx);

	/* The converter stays at 8 kHz: the speed is right all the same, but for the first moment. */
	slow = true;
	assert(!out->capture_start(cfg->out_ctx, 16000, AUDIOD_OUT_SPEAKER));
	frames = 30;
	record(cfg, 16000, &frames);
	frames = 200;
	const unsigned int got = record(cfg, 16000, &frames);
	assert(got > 15700 && got <= 16000);
	assert(!out->capture_stop(cfg->out_ctx));
	slow = false;

	/* A DSP that gives nothing any more is an error, a pause isn't. */
	assert(!out->capture_start(cfg->out_ctx, 8000, AUDIOD_OUT_SPEAKER));
	frames = 1;
	assert(out->capture_read(cfg->out_ctx, pcm, 160, &t, 100) == 160);
	for (int round = 0; round < 2; round++) {
		for (int i = 0; i < 19; i++)
			assert(out->capture_read(cfg->out_ctx, pcm, 160, &t, 100) == -ETIMEDOUT);
		frames = !round;
		assert(out->capture_read(cfg->out_ctx, pcm, 160, &t, 100) == (round ? -EIO : 160));
	}
	assert(!out->capture_stop(cfg->out_ctx) && !recording);
}

/* A call's place, level and mute reach the phone's route as they are, its errors come back. */
static void test_voice(const struct audiod_config *cfg) {
	static const struct {
		unsigned int out;
		enum audio_output route;
	} places[] = {{AUDIOD_OUT_EARPIECE, AUDIO_EARPIECE},
	        {AUDIOD_OUT_SPEAKER, AUDIO_SPEAKER},
	        {AUDIOD_OUT_HEADSET, AUDIO_HEADSET}};

	assert(cfg->call_volume == 3);
	assert(cfg->call_tone_level == 2);
	for (unsigned int i = 0; i < 3; i++) {
		assert(!cfg->out->voice(cfg->out_ctx,
		        &(struct player_voice){.output = places[i].out, .level = i + 1, .muted = i == 1}));
		assert(call.output == places[i].route && call.level == i + 1 && call.muted == (i == 1));
	}
	call_ret = -EIO;
	assert(cfg->out->voice(cfg->out_ctx, &(struct player_voice){.level = 2}) == -EIO);
	call_ret = 0;
	assert(!cfg->out->voice(cfg->out_ctx, &(struct player_voice){0}) && !call.level);
}

int main(void) {
	struct audiod_config cfg;
	static int16_t pcm[BLOCKS][640];
	static uint16_t want[BLOCKS][96];

	assert(!audiod_platform_config(&cfg));
	const struct player_out_ops *out = cfg.out;
	test_volume(&cfg, AUDIOD_OUT_SPEAKER);
	test_volume(&cfg, AUDIOD_OUT_HEADSET);
	test_headset(&cfg);
	test_report(&cfg);
	test_voice(&cfg);
	test_capture(&cfg);
	test_voice(&cfg);
	test_measure(&cfg);
	test_hung(&cfg);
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
	headset_steps = 0; /* and no routing script */
	assert(!audiod_platform_config(&cfg));
	assert(out->start(cfg.out_ctx, 16000, AUDIOD_OUT_HEADSET, AUDIOD_STEPS) == -ENODEV);
	assert(out->midi_start(cfg.out_ctx, AUDIOD_OUT_HEADSET, AUDIOD_STEPS, NULL) == -ENODEV);
	puts("PASS");
	return 0;
}
