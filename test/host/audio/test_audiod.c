/* SPDX-License-Identifier: MIT */
/*
 * audiod on the host: output rates, the resampler, EQ, volume curve and beeps; the
 * read-ahead with a storage stall; the player's state machine (open, play, pause, seek, stop,
 * gapless, rate changes, errors); and the bus service with its settings and accessory polling.
 *
 *   test_audiod WORKDIR [ring]    ring: only the ringing over playback
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

#include "../lib/check.h"
#include "audiod/capture.h"
#include "audiod/audiod.h"
#include "audiod/feed.h"
#include "audiod/pipeline.h"
#include "audiod/service.h"
#include "bus/bus.h"
#include "cache.h"
#include "call_tone.h"
#include "fakeout.h"
#include "lead.h"
#include "player.h"
#include "mp4.h"
#include "settings/settings.h"
#include "srt/srt.h"
#include "tags/tags.h"
#include "thread.h"

#define PI 3.14159265358979323846

static const char *work;

static void sleep_ms(long ms) {
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};

	nanosleep(&ts, NULL);
}

static long now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Threads react within their own periods, later on a loaded host: tests wait for what they
 * expect, up to WAIT_MS, instead of sleeping a fixed time. WAIT_MS and CALL_MS only bound a
 * failing run: under a load average of 100 and more a settings save (two fsyncs) takes seconds. */
#define WAIT_MS 60000
#define CALL_MS 60000
#define WAIT_UNTIL(cond)                     \
	do {                                     \
		long until_ = now_ms() + WAIT_MS;    \
		while (!(cond) && now_ms() < until_) \
			sleep_ms(10);                    \
		if (!(cond))                         \
			printf("%s:%d: timed out waiting for %s\n", __FILE__, __LINE__, #cond); \
	} while (0)

static char *wpath(const char *name) {
	static char buf[4][512];
	static int i;

	i = (i + 1) % 4;
	snprintf(buf[i], sizeof(buf[i]), "%s/%s", work, name);
	return buf[i];
}

/* A WAV whose sample i of channel c is a known function: a sine per channel plus the frame
 * index in the low bits, so that gaps, repeats and swaps show. */
static int16_t sig(size_t i, unsigned int c, unsigned int rate) {
	double f = c ? 660.0 : 440.0;

	return (int16_t)(lrint(8000.0 * sin(2 * PI * f * (double)i / rate)) & ~0xFF) |
	       (int16_t)((i + c * 7) & 0xFF);
}

static void make_wav(const char *name, double seconds, unsigned int rate, unsigned int ch) {
	size_t n = (size_t)lrint(seconds * rate);
	int16_t *s = malloc(n * ch * sizeof(*s));

	for (size_t i = 0; i < n; i++)
		for (unsigned int c = 0; c < ch; c++)
			s[i * ch + c] = sig(i, c, rate);
	CHECK_INT(wav_write(wpath(name), s, n, ch, rate), 0);
	free(s);
}

/* Frequency from rising zero crossings over the middle of a channel. */
static double zc_freq(const int16_t *s, size_t frames, unsigned int stride, unsigned int rate) {
	size_t first = 0, last = 0, count = 0;

	for (size_t i = frames / 10 + 1; i < frames - frames / 10; i++)
		if (s[(i - 1) * stride] < 0 && s[i * stride] >= 0) {
			if (!count)
				first = i;
			last = i;
			count++;
		}
	return count > 1 ? (double)(count - 1) * rate / (double)(last - first) : 0;
}

static double rms(const int16_t *s, size_t frames, unsigned int stride) {
	double acc = 0;

	for (size_t i = 0; i < frames; i++)
		acc += (double)s[i * stride] * s[i * stride];
	return sqrt(acc / (double)(frames ? frames : 1));
}

/* --- Pipeline pieces ------------------------------------------------------------------------- */

static void test_out_rate(void) {
	static const unsigned int t[][2] = {{8000, 32000}, {11025, 44100}, {12000, 48000},
	        {16000, 32000}, {22050, 44100}, {24000, 48000}, {32000, 32000}, {44100, 44100},
	        {48000, 48000}, {88200, 44100}, {96000, 48000}, {192000, 48000}, {7350, 44100},
	        {37800, 44100}, {64000, 32000}, {50000, 48000}, {0, 44100}};

	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (audiod_out_rate(t[i][0]) != t[i][1]) {
			fprintf(stderr, "out_rate(%u) = %u, expected %u\n", t[i][0], audiod_out_rate(t[i][0]),
			        t[i][1]);
			failures++;
		}
}

/* Resamples a whole signal in uneven chunks, as the decode thread does. */
static size_t resample_all(unsigned int in_rate, unsigned int ch, unsigned int out_rate,
        const int16_t *in, size_t n, int16_t **out, audiod_fir_fn fir) {
	struct audiod_resampler r;
	size_t cap, done = 0, pos = 0;

	CHECK_INT(audiod_resampler_init(&r, in_rate, ch, out_rate), 0);
	audiod_resampler_set_fir(&r, fir);
	cap = (size_t)((uint64_t)n * out_rate / in_rate) + 64;
	*out = calloc(cap * 2, sizeof(int16_t));
	while (pos < n) {
		size_t k = 37 + (pos * 7) % 1500;

		if (k > n - pos)
			k = n - pos;
		size_t room = audiod_resampler_max_out(&r, k);

		CHECK(done + room <= cap);
		if (done + room > cap)
			break;
		done += audiod_resample(&r, in + pos * ch, k, *out + done * 2, room);
		pos += k;
	}
	audiod_resampler_free(&r);
	return done;
}

static unsigned fir_calls;

/* Alternate a full result with a refusal and a partial result. The ARM
 * must resume at the next input, with the same history and phase. */
static unsigned fir_model(const int16_t *taps, unsigned phases, const int16_t *in,
        unsigned count, int16_t *out, unsigned stride) {
	unsigned mode = fir_calls++ % 3;
	unsigned n = mode == 0 ? count : mode == 1 ? 0 : count / 2;

	for (unsigned i = 0; i < n * phases; i++) {
		uint32_t sum = 0;
		for (unsigned j = 0; j < 64; j++)
			sum += taps[i % phases * 64 + j] * in[i / phases + j];
		int y = ((int64_t)(int32_t)sum + 16384) >> 15;
		out[i * stride] = y > 32767 ? 32767 : y < -32767 ? -32767 : y;
	}
	return n;
}

static void test_fir(void) {
	const size_t n = 3200;
	int16_t *in = malloc(n * 2 * sizeof(*in));
	uint32_t seed = 23;
	for (size_t i = 0; i < n * 2; i++) {
		seed = seed * 1664525u + 1013904223u;
		in[i] = (int16_t)(seed >> 16);
	}

	for (unsigned phases = 1; phases <= 7; phases++) {
		for (unsigned ch = 1; ch <= 2; ch++) {
			int16_t *ref, *out;
			unsigned rate = 8000 * phases;
			size_t want = resample_all(8000, ch, rate, in, n, &ref, NULL);

			fir_calls = 0;
			size_t got = resample_all(8000, ch, rate, in, n, &out, fir_model);
			CHECK_INT(got, want);
			if (got == want)
				CHECK(!memcmp(ref, out, got * 2 * sizeof(*out)));
			CHECK(phases == 1 || phases > 6 ? fir_calls == 0 : fir_calls >= 3);
			free(ref);
			free(out);
		}
	}
	free(in);
}

static void test_resampler(void) {
	static const struct {
		unsigned int in, ch, out;
		double f0, f1;
	} cases[] = {
	        {22050, 1, 44100, 1000, 1000},
	        {8000, 1, 32000, 440, 440},
	        {48000, 2, 48000, 997, 3000},
	        {44100, 2, 48000, 440, 15000},
	        {48000, 2, 44100, 440, 15000},
	        {37800, 2, 44100, 500, 1500},
	        {11025, 2, 44100, 300, 2000},
	        {96000, 2, 48000, 1000, 15000},
	};

	for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
		unsigned int in = cases[c].in, ch = cases[c].ch, out = cases[c].out;
		size_t n = in * 2;
		int16_t *s = malloc(n * ch * sizeof(*s)), *o;

		for (size_t i = 0; i < n; i++)
			for (unsigned int k = 0; k < ch; k++)
				s[i * ch + k] = (int16_t)lrint(
				        10000.0 * sin(2 * PI * (k ? cases[c].f1 : cases[c].f0) * i / in));
		size_t got = resample_all(in, ch, out, s, n, &o, NULL);
		double expect = (double)n * out / in;

		/* Lengths: everything but the filter's tail comes out. */
		CHECK(got <= expect + 2 && got + 200 > expect);
		for (unsigned int k = 0; k < 2; k++) {
			double f = zc_freq(o + k, got, 2, out),
			       want = ch == 1 || !k ? cases[c].f0 : cases[c].f1;
			double level = 20 * log10(rms(o + k, got, 2) / (10000.0 / sqrt(2.0)));

			if (fabs(f - want) > want * 0.001 || fabs(level) > 0.3) {
				fprintf(stderr, "resample %u/%u->%u ch%u: %.2f Hz (want %.0f), %.2f dB\n", in, ch,
				        out, k, f, want, level);
				failures++;
			}
		}
		if (ch == 1)
			for (size_t i = 0; i < got; i++)
				if (o[2 * i] != o[2 * i + 1]) {
					failures++;
					fprintf(stderr, "mono upmix differs at %zu\n", i);
					break;
				}
		if (in == out)
			CHECK(got == n && !memcmp(o, s, n * 4));
		free(s);
		free(o);
	}
}

/* Mono speaker and Bluetooth speech: level and pitch in the passband, the stopband of the full filter (its
 * source has everything; the limited one's has nothing up there), and no change with the chunks. */
static void test_resampler_mono(void) {
	static const unsigned int rates[] = {8000, 16000, 22050, 24000, 32000, 44100, 48000};
	static const struct {
		double hz, min_db, max_db;
		bool limited;
	} tones[] = {{440, -.3, .3, false}, {3000, -.3, .3, false}, {6000, -.5, .3, false},
	        {10000, -200, -48, false}, {440, -.3, .3, true}, {3000, -.5, .3, true}};

	for (size_t c = 0; c < sizeof(rates) / sizeof(rates[0]); c++)
		for (size_t t = 0; t < sizeof(tones) / sizeof(tones[0]); t++) {
			unsigned int in = rates[c], out = in <= 16000 ? 44100 : 16000;
			if (out == 44100 && (tones[t].hz > in * .4 || tones[t].limited))
				continue;
			size_t n = in, cap = out + 64, got[2];
			int16_t *s = malloc(n * sizeof(*s)), *o[2];

			for (size_t i = 0; i < n; i++)
				s[i] = (int16_t)lrint(10000.0 * sin(2 * PI * tones[t].hz * i / in));
			for (unsigned int run = 0; run < 2; run++) {
				struct audiod_resampler r;
				size_t done = 0;

				CHECK_INT(audiod_resampler_init_mono(&r, in, out, tones[t].limited), 0);
				CHECK(r.fast != NULL);
				o[run] = calloc(cap * 2, sizeof(int16_t));
				for (size_t pos = 0, k; pos < n; pos += k) {
					k = run ? 1 + pos * 7 % 1500 : 1152;
					k = k > n - pos ? n - pos : k;
					size_t room = audiod_resampler_max_out(&r, k);
					CHECK(done + room <= cap);
					if (done + room > cap)
						break;
					done += audiod_resample(&r, s + pos, k, o[run] + done * 2, room);
				}
				audiod_resampler_free(&r);
				got[run] = done;
			}
			CHECK(got[0] <= out && got[0] + (out == 44100 ? 70 : 40) > out);
			CHECK(got[0] == got[1] && !memcmp(o[0], o[1], got[0] * 4));
			for (size_t i = 0; i < got[0]; i++)
				if (o[0][2 * i] != o[0][2 * i + 1]) {
					failures++;
					break;
				}
			double level = 20 * log10(rms(o[0], got[0], 2) / (10000.0 / sqrt(2.0)) + 1e-9);
			double f = zc_freq(o[0], got[0], 2, out);
			if (level < tones[t].min_db || level > tones[t].max_db ||
			        (tones[t].min_db > -100 && fabs(f - tones[t].hz) > tones[t].hz * .001)) {
				fprintf(stderr, "mono %u->%u %s %.0f Hz: %.2f Hz, %.2f dB\n", in, out,
				        tones[t].limited ? "limited" : "full", tones[t].hz, f, level);
				failures++;
			}
			free(s);
			free(o[0]);
			free(o[1]);
		}
}

/* Stereo with the short filter: both channels' level and pitch, images and aliases, and no change
 * with the chunks. */
static void test_resampler_short(void) {
	static const struct {
		unsigned int in, ch, out;
		double f0, f1, stop; /* stop: a tone of the source the output can't carry, 0 for none */
	} cases[] = {{44100, 2, 48000, 440, 15000, 0}, {48000, 2, 44100, 1000, 15000, 23500},
	        {32000, 2, 44100, 440, 10000, 0}, {22050, 2, 44100, 300, 7000, 0},
	        {22050, 1, 48000, 300, 300, 0}, {96000, 2, 44100, 440, 14000, 30000}};

	for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
		for (unsigned int stop = 0; stop < (cases[c].stop ? 2 : 1); stop++) {
			unsigned int in = cases[c].in, ch = cases[c].ch, out = cases[c].out;
			size_t n = in, cap = out + 64, got[2];
			int16_t *s = malloc(n * ch * sizeof(*s)), *o[2];

			for (size_t i = 0; i < n; i++)
				for (unsigned int k = 0; k < ch; k++)
					s[i * ch + k] = (int16_t)lrint(10000.0 *
					        sin(2 * PI * (stop ? cases[c].stop : k ? cases[c].f1 : cases[c].f0) * i / in));
			for (unsigned int run = 0; run < 2; run++) {
				struct audiod_resampler r;
				size_t done = 0;

				CHECK_INT(audiod_resampler_init_short(&r, in, ch, out), 0);
				CHECK(r.fast != NULL);
				o[run] = calloc(cap * 2, sizeof(int16_t));
				for (size_t pos = 0, k; pos < n; pos += k) {
					k = run ? 1 + pos * 7 % 1500 : 1152;
					k = k > n - pos ? n - pos : k;
					size_t room = audiod_resampler_max_out(&r, k);
					CHECK(done + room <= cap);
					if (done + room > cap)
						break;
					done += audiod_resample(&r, s + pos * ch, k, o[run] + done * 2, room);
				}
				audiod_resampler_free(&r);
				got[run] = done;
			}
			CHECK(got[0] <= out + 1 && got[0] + 60 > out);
			CHECK(got[0] == got[1] && !memcmp(o[0], o[1], got[0] * 4));
			for (unsigned int k = 0; k < 2; k++) {
				double level = 20 * log10(rms(o[0] + k, got[0], 2) / (10000.0 / sqrt(2.0)) + 1e-9);
				double want = k ? cases[c].f1 : cases[c].f0, f = zc_freq(o[0] + k, got[0], 2, out);
				bool ok = stop ? level < -35 : fabs(level) < .5 && fabs(f - want) < want * .001;
				if (!ok) {
					fprintf(stderr, "short %u/%u->%u ch%u %s: %.2f Hz (want %.0f), %.2f dB\n", in, ch,
					        out, k, stop ? "stop" : "pass", f, want, level);
					failures++;
				}
			}
			free(s);
			free(o[0]);
			free(o[1]);
		}
}

static double eq_measure(unsigned int rate, const int8_t gains[AUDIOD_EQ_BANDS], double f) {
	struct audiod_eq eq;
	size_t n = rate; /* 1 s */
	int16_t *s = malloc(n * 4);
	double in_rms, out_rms;

	audiod_eq_init(&eq, rate);
	audiod_eq_set(&eq, gains);
	for (size_t i = 0; i < n; i++)
		s[2 * i] = s[2 * i + 1] = (int16_t)lrint(4000.0 * sin(2 * PI * f * i / rate));
	in_rms = rms(s + n, n / 2, 2);
	audiod_eq_process(&eq, s, n);
	out_rms = rms(s + n, n / 2, 2);
	CHECK(rms(s + n + 1, n / 2, 2) == out_rms);
	free(s);
	return 20 * log10(out_rms / in_rms);
}

static void test_eq(void) {
	static const unsigned int rates[] = {32000, 44100, 48000};
	static const double freqs[] = {40, 100, 300, 1000, 3000, 8000, 12000};

	for (unsigned int r = 0; r < 3; r++) {
		for (unsigned int p = 0; p < AUDIOD_EQ_PRESETS; p++) {
			struct audiod_eq eq;

			audiod_eq_init(&eq, rates[r]);
			audiod_eq_set(&eq, audiod_eq_presets[p]);
			for (unsigned int i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
				double m = eq_measure(rates[r], audiod_eq_presets[p], freqs[i]);
				double d = audiod_eq_response_db(&eq, freqs[i]);

				if (fabs(m - d) > 0.15) {
					fprintf(stderr, "eq %s at %u Hz, %.0f Hz: measured %.2f dB, designed %.2f\n",
					        audiod_eq_name(p), rates[r], freqs[i], m, d);
					failures++;
				}
			}
			/* The bass preset's low band: its +6 dB within 1 dB at 40 Hz. */
			if (p == AUDIOD_EQ_BASS)
				CHECK(fabs(audiod_eq_response_db(&eq, 40) - 6.0) < 1.0);
			if (p == AUDIOD_EQ_TREBLE)
				CHECK(fabs(audiod_eq_response_db(&eq, 14000) - 6.0) < 1.0);
		}
	}

	/* Flat is bit-exact; a full-scale signal boosted 12 dB saturates without wrapping. */
	struct audiod_eq eq;
	int16_t s[2000], ref[2000];
	static const int8_t loud[AUDIOD_EQ_BANDS] = {12, 12, 12, 12, 12};

	for (unsigned int i = 0; i < 1000; i++)
		s[2 * i] = s[2 * i + 1] = ref[2 * i] = ref[2 * i + 1] =
		        (int16_t)lrint(32767 * sin(2 * PI * 100 * i / 44100.0));
	audiod_eq_init(&eq, 44100);
	audiod_eq_process(&eq, s, 1000);
	CHECK(!memcmp(s, ref, sizeof(s)));
	audiod_eq_set(&eq, loud);
	audiod_eq_process(&eq, s, 1000);
	for (unsigned int i = 1; i < 1000; i++)
		if ((ref[2 * i] > 16000 && s[2 * i] < 0) || (ref[2 * i] < -16000 && s[2 * i] > 0)) {
			fprintf(stderr, "eq wrapped at %u: %d -> %d\n", i, ref[2 * i], s[2 * i]);
			failures++;
			break;
		}
}

static void test_volume(void) {
	int16_t t[AUDIOD_STEPS + 1];
	struct audiod_volume v, prev = {0};

	/* The EL71 loudspeaker: 3 dB per step to step 10, 1.5 dB above (its script). */
	t[0] = t[1] = -1000;
	for (unsigned int s = 2; s <= AUDIOD_STEPS; s++)
		t[s] = (int16_t)(s <= 10 ? -90 - 30 * (10 - (int)s) : -15 * (16 - (int)s));
	audiod_volume_map(t, 0, &v);
	CHECK(v.step == 1 && v.gain == 0);
	audiod_volume_map(t, AUDIOD_VOLUME_MAX, &v);
	CHECK(v.step == AUDIOD_STEPS && v.gain == 32768 && v.db10 == 0);
	for (unsigned int l = 1; l <= AUDIOD_VOLUME_MAX; l++) {
		audiod_volume_map(t, l, &v);
		double total = t[v.step] / 10.0 + 20 * log10(v.gain / 32768.0);
		double want =
		        t[2] / 10.0 + (t[AUDIOD_STEPS] - t[2]) / 10.0 * (l - 1) / (AUDIOD_VOLUME_MAX - 1);

		CHECK(v.gain <= 32768 && v.step >= 2);
		CHECK(fabs(total - want) < 0.11);
		CHECK(l == 1 || v.db10 > prev.db10);
		prev = v;
	}
	int16_t s[4] = {32767, -32768, 1000, -1};

	audiod_gain(s, 4, 16384);
	CHECK(s[0] == 16384 && s[1] == -16384 && s[2] == 500 && s[3] == 0);
}

static void test_beep(void) {
	struct audiod_beep_gen b;
	int16_t s[2 * 4800];

	audiod_beep_init(&b);
	CHECK(!audiod_beep_active(&b));
	CHECK_INT(audiod_beep_ms(AUDIOD_BEEP_KEY), 25);
	CHECK_INT(audiod_beep_ms(AUDIOD_BEEP_ERROR), 300);
	CHECK_INT(audiod_beep_ms(AUDIOD_BEEP_CALL_LOST), 1000);
	audiod_beep_start(&b, AUDIOD_BEEP_CONFIRM, 48000);
	for (unsigned int i = 0; i < 4800; i++)
		s[2 * i] = s[2 * i + 1] = 10000;
	audiod_beep_mix(&b, s, 4800); /* 100 ms of the 140 ms beep */
	CHECK(audiod_beep_active(&b));
	/* 50 ms in: the music is ducked by 12 dB and the 880 Hz tone is there. */
	double f = 0;
	{
		int16_t ac[2 * 960];

		for (unsigned int i = 0; i < 960; i++)
			ac[2 * i] = (int16_t)(s[2 * (1920 + i)] - 2500);
		f = zc_freq(ac, 960, 2, 48000);
	}
	CHECK(fabs(f - 880) < 20);
	for (unsigned int i = 0; i < 4800; i++)
		s[2 * i] = s[2 * i + 1] = 10000;
	audiod_beep_mix(&b, s, 4800);
	CHECK(!audiod_beep_active(&b));
	CHECK(s[2 * 4799] == 10000);

	/* Levels (the key tones setting): the loudest is the full -12 dBFS, each step 2.5 dB less. */
	int peak[AUDIOD_BEEP_LEVELS + 1];
	for (unsigned int level = 0; level <= AUDIOD_BEEP_LEVELS; level++) {
		audiod_beep_init(&b);
		audiod_beep_start(&b, AUDIOD_BEEP_WARNING | level << 8, 48000);
		memset(s, 0, sizeof(s));
		audiod_beep_mix(&b, s, 4800);
		peak[level] = 0;
		for (unsigned int i = 0; i < 2 * 4800; i++)
			peak[level] = abs(s[i]) > peak[level] ? abs(s[i]) : peak[level];
	}
	CHECK(abs(peak[0] - 8192) <= 2);
	CHECK(abs(peak[AUDIOD_BEEP_LEVELS] - 8192) <= 2);
	double db = 20 * log10((double)peak[AUDIOD_BEEP_LEVELS] / peak[1]);
	CHECK(fabs(db - 2.5 * (AUDIOD_BEEP_LEVELS - 1)) < 0.2);
	audiod_beep_init(&b);
	audiod_beep_start(&b, AUDIOD_BEEP_KEY | (AUDIOD_BEEP_LEVELS + 1) << 8, 48000);
	CHECK(!audiod_beep_active(&b));

	/* A tone (Java's): its frequency for its length, at its level, then silence. */
	audiod_beep_init(&b);
	audiod_tone_start(&b, AUDIOD_TONE(1500, 60, AUDIOD_BEEP_LEVELS), 48000);
	CHECK(audiod_beep_active(&b));
	memset(s, 0, sizeof(s));
	audiod_beep_mix(&b, s, 4800);
	f = zc_freq(s + 2 * 480, 1920, 2, 48000); /* 10 to 50 ms */
	CHECK(fabs(f - 1500) < 30);
	int tone_peak = 0;
	for (unsigned int i = 0; i < 2 * 2880; i++)
		tone_peak = abs(s[i]) > tone_peak ? abs(s[i]) : tone_peak;
	CHECK(abs(tone_peak - 8192) <= 2);
	CHECK(s[2 * 3000] == 0 && s[2 * 4799] == 0); /* over after 60 ms */
	/* Out of range: nothing starts. */
	audiod_beep_init(&b);
	audiod_tone_start(&b, AUDIOD_TONE(1000, 0, 0), 48000);
	audiod_tone_start(&b, AUDIOD_TONE(16000, 50, 0), 8000);
	CHECK(!audiod_beep_active(&b));
}

/* --- Read-ahead ------------------------------------------------------------------------------ */

struct stall {
	uint64_t at;
	unsigned int ms;
	bool done;
	unsigned int reads;
};

static void stall_hook(void *arg, unsigned int slot, uint64_t off) {
	struct stall *s = arg;

	(void)slot;
	s->reads++;
	/* Only around `at`: probing reads the end of the file for tags. */
	if (!s->done && off >= s->at && off < s->at + 65536 && s->ms) {
		s->done = true;
		sleep_ms(s->ms);
	}
}

static void test_cache(void) {
	const size_t size = 300000;
	uint8_t *data = malloc(size), buf[5000];
	struct acache *c = acache_create(4096, 8, 0);
	struct acache_file f, g;
	struct acache_stats st;
	struct stall hk = {0};
	int fd;

	for (size_t i = 0; i < size; i++)
		data[i] = (uint8_t)(i * 7 + (i >> 9));
	fd = open(wpath("cache.bin"), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(write(fd, data, size) == (ssize_t)size);
	close(fd);
	CHECK(c != NULL);
	acache_set_hook(c, stall_hook, &hk);
	CHECK_INT(acache_open(c, 0, wpath("cache.bin"), &f), 0);
	CHECK_INT(acache_open(c, 1, wpath("cache.bin"), &g), 0);
	CHECK_INT(acache_open(c, 0, wpath("missing.bin"), &f), -ENOENT);
	CHECK_INT(acache_open(c, 0, wpath("cache.bin"), &f), 0);
	CHECK(f.r.size(f.r.ctx) == size);

	/* Sequential reads in odd sizes, with random seeks in the other file between them. */
	uint64_t pos = 0;
	unsigned int seed = 1;

	while (pos < size) {
		size_t want = 1 + (seed = seed * 1103515245u + 12345u) % 4999;
		ssize_t got = f.r.read(f.r.ctx, buf, want);

		CHECK(got > 0);
		if (got <= 0)
			break;
		CHECK(!memcmp(buf, data + pos, (size_t)got));
		pos += (uint64_t)got;
		uint64_t at = (seed >> 8) % size;

		CHECK_INT(g.r.seek(g.r.ctx, at), 0);
		got = g.r.read(g.r.ctx, buf, 100);
		CHECK(got > 0 && !memcmp(buf, data + at, (size_t)got));
	}
	CHECK(f.r.read(f.r.ctx, buf, 10) == 0);
	CHECK_INT(f.r.seek(f.r.ctx, size + 1), -1);
	acache_get_stats(c, &st);
	CHECK(st.hits > st.misses);

	/* The read-ahead: once the decoder has read a block, the next ones arrive on their own. */
	CHECK_INT(f.r.seek(f.r.ctx, 0), 0);
	acache_set_active(c, 0);
	/* After a seek, the second read counts as sequential (cache.h). */
	CHECK(f.r.read(f.r.ctx, buf, 10) == 10);
	CHECK(f.r.read(f.r.ctx, buf, 10) == 10);
	WAIT_UNTIL((acache_get_stats(c, &st), st.ahead_bytes >= 3 * 4096));
	CHECK(st.ahead_bytes >= 3 * 4096);
	/* A truncated block must not send the reader into a retry loop. */
	CHECK_INT(acache_open(c, 1, wpath("cache.bin"), &g), 0);
	CHECK_INT(truncate(wpath("cache.bin"), 4096), 0);
	acache_set_active(c, 1);
	WAIT_UNTIL((acache_get_stats(c, &st), st.error == -EIO));
	unsigned reads = st.reads;
	sleep_ms(30);
	acache_get_stats(c, &st);
	CHECK(st.reads == reads);
	CHECK_INT(g.r.read(g.r.ctx, buf, sizeof(buf)), 4096);
	CHECK_INT(g.r.read(g.r.ctx, buf, 1), -1);
	fd = open(wpath("cache.bin"), O_WRONLY, 0644);
	CHECK(write(fd, data, size) == (ssize_t)size);
	close(fd);
	CHECK_INT(g.r.read(g.r.ctx, buf, 1), 1);
	CHECK(buf[0] == data[4096]);
	acache_close(c, 1);
	CHECK(g.r.read(g.r.ctx, buf, 10) < 0);
	acache_destroy(c);
	free(data);
}

struct restore {
	const char *path;
	const uint8_t *data;
	size_t size;
	unsigned int ms;
};

static void *restore_file(void *arg) {
	struct restore r = *(struct restore *)arg;

	sleep_ms(r.ms);
	int fd = open(r.path, O_WRONLY);
	CHECK(write(fd, r.data, r.size) == (ssize_t)r.size);
	close(fd);
	return NULL;
}

/* Another program's large read holds the file system for a while before each read of ours: the
 * read-ahead takes several blocks at once, so that a WAV file still keeps up, and doesn't come back
 * for every single block while plenty is there. */
static void behind_hook(void *arg, unsigned int slot, uint64_t off) {
	(void)slot;
	(void)off;
	(*(unsigned int *)arg)++;
}

static void test_cache_runs(void) {
	const size_t size = 1 << 20, bs = 8192;
	uint8_t *data = malloc(size), *buf = malloc(bs);
	struct acache *c = acache_create(bs, 32, 0);
	struct acache_file f;
	struct acache_stats st;
	unsigned int reads = 0;

	for (size_t i = 0; i < size; i++)
		data[i] = (uint8_t)(i * 13 + (i >> 11));
	int fd = open(wpath("runs.bin"), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(write(fd, data, size) == (ssize_t)size);
	close(fd);
	acache_set_hook(c, behind_hook, &reads);
	CHECK_INT(acache_open(c, 0, wpath("runs.bin"), &f), 0);
	acache_set_active(c, 0);
	WAIT_UNTIL((acache_get_stats(c, &st), st.ahead_bytes >= 28 * bs));
	CHECK(reads <= 8);
	for (size_t at = 0; at < size; at += bs) {
		uint64_t left = size - at - bs, full = left < 24 * bs ? left : 24 * bs;

		CHECK_INT(f.r.read(f.r.ctx, buf, bs), bs);
		CHECK(!memcmp(buf, data + at, bs));
		WAIT_UNTIL((acache_get_stats(c, &st), st.ahead_bytes >= full));
		CHECK(st.ahead_bytes >= full);
	}
	CHECK(reads <= size / bs / 4 + 6);
	acache_destroy(c);

	/* A read that fails for a moment is no end of the song. Use the inactive
	 * slot so read-ahead can't cache the first block before the truncate. */
	c = acache_create(bs, 32, 0);
	CHECK_INT(acache_open(c, 1, wpath("runs.bin"), &f), 0);
	CHECK_INT(truncate(wpath("runs.bin"), 0), 0);
	pthread_t back;
	pthread_create(&back, NULL, restore_file, &(struct restore){wpath("runs.bin"), data, size, 250});
	CHECK_INT(f.r.read(f.r.ctx, buf, bs), bs);
	CHECK(!memcmp(buf, data, bs));
	acache_get_stats(c, &st);
	CHECK(st.retries >= 1);
	pthread_join(back, NULL);
	acache_destroy(c);
	free(data);
	free(buf);
}

/* --- Player ---------------------------------------------------------------------------------- */

#define MAX_EVENTS 256

struct events {
	pthread_mutex_t mu;
	unsigned int n;
	uint16_t type[MAX_EVENTS];
	struct audiod_msg m[MAX_EVENTS];
};

static void on_event(void *arg, uint16_t type, const struct audiod_msg *m, size_t len) {
	struct events *e = arg;

	pthread_mutex_lock(&e->mu);
	if (e->n < MAX_EVENTS) {
		e->type[e->n] = type;
		memset(&e->m[e->n], 0, sizeof(e->m[0]));
		memcpy(&e->m[e->n], m, len);
		e->n++;
	}
	pthread_mutex_unlock(&e->mu);
}

static int find_event(struct events *e, uint16_t type, unsigned int from) {
	int at = -1;

	pthread_mutex_lock(&e->mu);
	for (unsigned int i = from; i < e->n && at < 0; i++)
		if (e->type[i] == type)
			at = (int)i;
	pthread_mutex_unlock(&e->mu);
	return at;
}

static void steps(int16_t t[AUDIOD_STEPS + 1]) {
	for (unsigned int s = 0; s <= AUDIOD_STEPS; s++)
		t[s] = (int16_t)(s <= 1 ? -1000 : -30 * (AUDIOD_STEPS - (int)s));
}

static const struct player_out_ops *player_ops = &fakeout_ops;

static struct player *make_player(
        struct fakeout *fo, struct events *ev, bool offline, unsigned int ring_ms) {
	struct player_config pc = {0};
	struct player *p;

	steps(pc.step_db10[0]);
	steps(pc.step_db10[1]);
	pc.out = player_ops;
	pc.out_ctx = fo;
	pc.offline = offline;
	pc.ring_ms = ring_ms;
	pc.event = on_event;
	pc.event_arg = ev;
	memset(ev, 0, sizeof(*ev));
	pthread_mutex_init(&ev->mu, NULL);
	CHECK_INT(player_create(&pc, &p), 0);
	player_set_volume(p, AUDIOD_VOLUME_MAX);
	return p;
}

/* The fake output behind an output that also counts key clicks (test_beep's key click part). */
struct click_out {
	struct fakeout *fo;
	unsigned int clicks;
};

/* An output whose ctx is a struct click_out: the fake output's, plus a key click counter. */
static int c_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	return fakeout_ops.start(((struct click_out *)ctx)->fo, rate, output, step);
}

static size_t c_block(void *ctx) {
	return fakeout_ops.block(((struct click_out *)ctx)->fo);
}

static int c_write(void *ctx, const int16_t *s, size_t n) {
	return fakeout_ops.write(((struct click_out *)ctx)->fo, s, n);
}

static int c_stop(void *ctx) {
	return fakeout_ops.stop(((struct click_out *)ctx)->fo);
}

static int c_key_click(void *ctx) {
	((struct click_out *)ctx)->clicks++;
	return 0;
}

static int c_no_click(void *ctx) {
	((struct click_out *)ctx)->clicks++;
	return -ENOTSUP;
}

/* Checks that out (stereo) holds the WAV signal's frames from..from+n at offset. */
static bool same_signal(const int16_t *out, size_t from, size_t n, unsigned int rate,
        unsigned int ch, const char *what) {
	for (size_t i = 0; i < n; i++)
		for (unsigned int c = 0; c < 2; c++)
			if (out[2 * i + c] != sig(from + i, ch == 1 ? 0 : c, rate)) {
				fprintf(stderr, "%s: frame %zu ch %u is %d, expected %d (source frame %zu)\n", what,
				        i, c, out[2 * i + c], sig(from + i, ch == 1 ? 0 : c, rate), from + i);
				failures++;
				return false;
			}
	return true;
}

/* The WAV decoder with its calls counted, delayed, held or failed. */
static struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	unsigned int decodes, delay_us;
	bool hold, held;
	long fail_ms; /* a seek to this position fails, -1: none */
} ctl = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .fail_ms = -1};

struct ctl_dec {
	struct dec *d;
};

static int ctl_open(void *state, const struct dec_reader *rd, const struct dec_probe *probe) {
	(void)probe;
	return dec_open_with(&((struct ctl_dec *)state)->d, rd, NULL, dec_backend_named("wav"));
}

static void ctl_info(void *state, struct dec_info *out) {
	dec_get_info(((struct ctl_dec *)state)->d, out);
}

static long ctl_decode(void *state, int16_t *pcm, size_t max) {
	pthread_mutex_lock(&ctl.mu);
	ctl.decodes++;
	while (ctl.hold) {
		ctl.held = true;
		pthread_cond_wait(&ctl.cv, &ctl.mu);
	}
	ctl.held = false;
	unsigned int us = ctl.delay_us;
	pthread_mutex_unlock(&ctl.mu);
	if (us)
		nanosleep(&(struct timespec){0, us * 1000L}, NULL);
	return dec_decode(((struct ctl_dec *)state)->d, pcm, max);
}

static long ctl_seek(void *state, uint32_t ms) {
	return (long)ms == ctl.fail_ms ? DEC_ERR_CORRUPT : dec_seek(((struct ctl_dec *)state)->d, ms);
}

static void ctl_close(void *state) {
	dec_close(((struct ctl_dec *)state)->d);
}

static const struct dec_backend ctl_backend = {.name = "wav-test",
        .format = TAGS_FMT_WAV,
        .rank = DEC_RANK_DSP,
        .state_size = sizeof(struct ctl_dec),
        .open = ctl_open,
        .info = ctl_info,
        .decode = ctl_decode,
        .seek = ctl_seek,
        .close = ctl_close};

static unsigned int ctl_decodes(void) {
	pthread_mutex_lock(&ctl.mu);
	unsigned int n = ctl.decodes;
	pthread_mutex_unlock(&ctl.mu);
	return n;
}

static void ctl_hold(bool on) {
	pthread_mutex_lock(&ctl.mu);
	ctl.hold = on;
	pthread_cond_broadcast(&ctl.cv);
	pthread_mutex_unlock(&ctl.mu);
}

static bool ctl_held(void) {
	pthread_mutex_lock(&ctl.mu);
	bool held = ctl.held;
	pthread_mutex_unlock(&ctl.mu);
	return held;
}

/* A video PCM feed can end mid-frame. Check the complete frames across
   odd and full chunk sizes and after a seek into the retained tail. */
static void test_pcm_feed(unsigned int ch) {
	uint8_t wav[20000];
	int16_t samples[2048 * 2];
	make_wav("feed.wav", 0.1, 48000, ch);
	FILE *fp = fopen(wpath("feed.wav"), "rb");
	CHECK(fp);
	if (!fp)
		return;
	size_t len = fread(wav, 1, sizeof(wav), fp);
	CHECK(feof(fp) && !ferror(fp));
	fclose(fp);
	if (!len)
		return;
	struct audiod_feed_info info = {.format = TAGS_FMT_WAV, .channels = ch, .sample_rate = 48000};
	struct audiod_feed *f = audiod_feed_create(AUDIOD_FEED_BACK + sizeof(wav), &info);
	CHECK(f);
	if (!f)
		return;
	CHECK_INT(audiod_feed_put(f, NULL, 0, wav, len - 1), 0);
	audiod_feed_end(f);
	struct dec_reader rd;
	struct dec_probe probe;
	struct dec *d = NULL;
	audiod_feed_reader(f, &rd);
	audiod_feed_probe(f, &probe);
	CHECK_INT(dec_open_known(&d, &rd, &probe), 0);
	if (d) {
		CHECK_INT(dec_decode(d, NULL, 0), 0);
		size_t pos = 0;
		while (pos < 4799) {
			long n = dec_decode(d, samples, pos ? 2048 : 3);
			CHECK(n > 0 && n <= 2048);
			if (n <= 0 || n > 2048)
				break;
			for (long i = 0; i < n; i++)
				for (unsigned int c = 0; c < ch; c++)
					CHECK_INT(samples[i * ch + c], sig(pos + i, c, 48000));
			pos += (size_t)n;
		}
		CHECK_INT(pos, 4799);
		CHECK_INT(dec_decode(d, samples, 1), 0);
		CHECK_INT(dec_seek(d, 75), 75);
		CHECK_INT(dec_decode(d, samples, 2048), 1199);
		CHECK_INT(samples[0], sig(3600, 0, 48000));
		dec_close(d);
	}
	audiod_feed_unref(f);
}

static unsigned int wireless;

static unsigned int wireless_rate(void) {
	return wireless;
}

static int wireless_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	return wireless && rate != wireless ? -EINVAL : fakeout_ops.start(ctx, rate, output, step);
}

/* A paused feed when a wireless output of another rate connects: it can't seek, so it goes on
 * from what is decoded next, and the position says so. */
static void test_feed_rate(void) {
	static uint8_t wav[200000];
	make_wav("feedrate.wav", 1.0, 48000, 2);
	FILE *fp = fopen(wpath("feedrate.wav"), "rb");
	CHECK(fp);
	if (!fp)
		return;
	size_t len = fread(wav, 1, sizeof(wav), fp);
	fclose(fp);
	struct audiod_feed_info info = {.format = TAGS_FMT_WAV, .channels = 2, .sample_rate = 48000};
	struct audiod_feed *f = audiod_feed_create(AUDIOD_FEED_BACK + sizeof(wav), &info);
	CHECK_INT(audiod_feed_put(f, NULL, 0, wav, len), 0);
	audiod_feed_end(f);

	struct player_out_ops ops = fakeout_ops;
	ops.start = wireless_start;
	ops.preferred_rate = wireless_rate;
	struct fakeout fo;
	struct events ev;
	fakeout_init(&fo, 640, false);
	player_ops = &ops;
	struct player *p = make_player(&fo, &ev, true, 400);
	player_ops = &fakeout_ops;
	CHECK_INT(player_open_feed(p, f, 3000, false), 0);
	audiod_feed_unref(f);
	struct player_stats ps;
	WAIT_UNTIL((player_get_stats(p, &ps), ps.decoded_frames > 14400));
	wireless = 44100;
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, WAIT_MS), 0);
	struct audiod_status st;
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.out_rate == 44100);
	WAIT_UNTIL(find_event(&ev, AUDIOD_EVT_END, 0) >= 0); /* sent after the player is idle */
	CHECK(find_event(&ev, AUDIOD_EVT_ERROR, 0) < 0 && find_event(&ev, AUDIOD_EVT_END, 0) >= 0);
	/* Of the second at most the ring's 400 ms are lost. */
	int16_t *out;
	size_t n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 44100 * 6 / 10 && n < 44100 * 75 / 100);
	free(out);
	player_destroy(p);
	wireless = 0;
	fakeout_free(&fo);
}

/* The largest difference between the channels, and the peak, of the frames [from, to). */
static int apart(const int16_t *s, size_t from, size_t to, int *peak) {
	int most = 0;

	*peak = 0;
	for (size_t i = from; i < to; i++) {
		int d = abs(s[2 * i] - s[2 * i + 1]);
		most = d > most ? d : most;
		*peak = abs(s[2 * i]) > *peak ? abs(s[2 * i]) : *peak;
	}
	return most;
}

/* SGOLD's loudspeaker is mono at 16 kHz, a headset beside it is not: a track goes over to it in
 * stereo at its own rate, and back. */
static void test_mono_output_and_sink(void) {
	struct player_out_ops ops = fakeout_ops;
	struct audiod_status st;
	struct fakeout fo;
	struct events ev;
	int16_t *out;
	int peak;

	make_wav("sink.wav", 6.0, 44100, 2);
	ops.start = wireless_start;
	ops.preferred_rate = wireless_rate;
	ops.fixed_rate = 16000;
	ops.mono = true;
	wireless = 0;
	fakeout_init(&fo, 640, true);
	player_ops = &ops;
	struct player *p = make_player(&fo, &ev, true, 500);
	player_ops = &fakeout_ops;
	CHECK_INT(player_open(p, 0, wpath("sink.wav"), 0, true), 0);
	WAIT_UNTIL((player_status(p, &st), st.position_ms > 300));
	CHECK(st.out_rate == 16000);
	size_t n = fakeout_take(&fo, &out) / 2;
	CHECK(n > 1600 && apart(out, 0, n, &peak) == 0 && peak > 1000);
	free(out);

	wireless = 44100;
	WAIT_UNTIL((player_status(p, &st), st.out_rate == 44100));
	uint32_t from = st.position_ms;
	WAIT_UNTIL((player_status(p, &st), st.position_ms > from + 500));
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n > 8820 && apart(out, n - 4410, n, &peak) > 1000 && peak > 1000);
	free(out);

	wireless = 0;
	WAIT_UNTIL((player_status(p, &st), st.state == AUDIOD_PAUSED)); /* not from the loudspeaker unasked */
	CHECK_INT(player_play(p), 0);
	WAIT_UNTIL((player_status(p, &st), st.state == AUDIOD_PLAYING && st.out_rate == 16000));
	from = st.position_ms;
	WAIT_UNTIL((player_status(p, &st), st.position_ms > from + 500));
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n > 1600 && apart(out, n - 800, n, &peak) == 0 && peak > 1000);
	free(out);
	player_destroy(p);
	fakeout_free(&fo);
}

static void test_player_basic(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;
	int16_t *out;
	size_t n;

	make_wav("a44.wav", 1.5, 44100, 2);

	/* A timed-out PCM write still owns the device until stop. A new track must play. */
	fakeout_init(&fo, 640, false);
	fo.fail_write = -ETIMEDOUT;
	p = make_player(&fo, &ev, true, 0);
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
	WAIT_UNTIL((player_status(p, &st), st.state == AUDIOD_PAUSED));
	CHECK(st.state == AUDIOD_PAUSED);
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 5000), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.position_ms == 1500);
	player_destroy(p);
	CHECK(fo.starts == 2 && fo.stops == 2 && !fo.running);
	fakeout_free(&fo);

	fakeout_init(&fo, 640, false);
	p = make_player(&fo, &ev, true, 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.track == 0);
	CHECK_INT(player_play(p), -ENOENT);
	CHECK_INT(player_seek(p, 0), -ENOENT);

	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.track == 1 && st.out_rate == 44100);
	CHECK(st.sample_rate == 44100 && st.channels == 2 && st.duration_ms == 1500);
	CHECK(st.position_ms == 1500);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 66150 && n < 66150 + 320);
	same_signal(out, 0, 66150, 44100, 2, "play");
	free(out);
	CHECK(fo.starts == 1 && fo.stops == 1 && fo.start_rate[0] == 44100);
	WAIT_UNTIL(find_event(&ev, AUDIOD_EVT_END, 0) >= 0);
	int t = find_event(&ev, AUDIOD_EVT_TRACK, 0), e = find_event(&ev, AUDIOD_EVT_END, 0);

	CHECK(t >= 0 && e > t);
	if (e >= 0)
		CHECK(ev.m[e].u.end.track == 1 && !ev.m[e].u.end.next_started);

	/* Play again from the end: starts over. */
	fo.n = 0;
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 66150);
	same_signal(out, 0, 66150, 44100, 2, "replay");
	free(out);

	/* Seek while paused, then play: the output starts at the sought frame (WAV seeks exactly). */
	fo.n = 0;
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, false), 0);
	CHECK_INT(player_seek(p, 1000), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_PAUSED && st.position_ms == 1000 && st.track == 2);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 22050 && n < 22050 + 320);
	same_signal(out, 44100, 22050, 44100, 2, "seek");
	free(out);

	/* Open at a position. */
	fo.n = 0;
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 500, true), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	same_signal(out, 22050, 44100, 44100, 2, "open at 500 ms");
	free(out);

	/* A failed speculative open leaves the current track alone and reports a different
	   source from the real attempt at the end of the song. */
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, false), 0);
	player_status(p, &st);
	uint32_t current = st.track;
	unsigned int before = ev.n;
	CHECK_INT(player_open(p, 1, wpath("missing.wav"), 0, true), -ENOENT);
	e = find_event(&ev, AUDIOD_EVT_ERROR, before);
	CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_PRELOAD);
	player_status(p, &st);
	CHECK(st.track == current && st.state == AUDIOD_PAUSED);
	fo.n = 0;
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 66150 && n < 66150 + 320);
	if (n >= 66150)
		same_signal(out, 0, 66150, 44100, 2, "failed preload");
	free(out);

	before = ev.n;
	CHECK_INT(player_open(p, 0, wpath("missing.wav"), 0, true), -ENOENT);
	e = find_event(&ev, AUDIOD_EVT_ERROR, before);
	CHECK(e >= 0 && ev.m[e].u.error.error == -ENOENT && ev.m[e].u.error.where == AUDIOD_AT_READ);
	CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_FILE);

	/* Video close and seek abort a live feed before stopping audiod. A blocked
	   read is cancelled. Delay stop until the decoder has handled the cancellation. */
	struct audiod_feed_info pcm = {.format = TAGS_FMT_WAV, .channels = 2, .sample_rate = 44100};
	struct audiod_feed *live = audiod_feed_create(
	        AUDIOD_FEED_BACK + AUDIOD_FEED_LOOKAHEAD + 8192, &pcm);
	CHECK(live);
	if (live) {
		uint8_t start[8192];
		FILE *file = fopen(wpath("a44.wav"), "rb");
		CHECK(file && fread(start, 1, sizeof(start), file) == sizeof(start));
		if (file)
			fclose(file);
		CHECK_INT(audiod_feed_put(live, NULL, 0, start, sizeof(start)), 0);
		before = ev.n;
		CHECK_INT(player_open_feed(p, live, 0, true), 0);
		WAIT_UNTIL(!audiod_feed_queued(live));
		/* A delayed queue preload must not take the feed away from the video. */
		player_status(p, &st);
		uint32_t feed_track = st.track;
		CHECK_INT(player_open(p, 1, wpath("a44.wav"), feed_track + 1, false), -ECANCELED);
		player_status(p, &st);
		CHECK(st.track == feed_track && !st.has_next);
		CHECK(!audiod_feed_read_aborted(live));
		audiod_feed_abort(live);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		CHECK(audiod_feed_read_aborted(live));
		CHECK(find_event(&ev, AUDIOD_EVT_ERROR, before) < 0);
		player_stop(p);
		audiod_feed_unref(live);
	}

	/* An ended feed missing its WAV header is a real I/O error. */
	live = audiod_feed_create(AUDIOD_FEED_BACK + AUDIOD_FEED_LOOKAHEAD + 1, &pcm);
	CHECK(live);
	if (live) {
		before = ev.n;
		audiod_feed_end(live);
		CHECK_INT(player_open_feed(p, live, 0, true), -EIO);
		audiod_feed_abort(live);
		CHECK(!audiod_feed_read_aborted(live));
		e = find_event(&ev, AUDIOD_EVT_ERROR, before);
		CHECK(e >= 0 && ev.m[e].u.error.error == -EIO &&
		        ev.m[e].u.error.source == AUDIOD_ERROR_FEED);
		audiod_feed_unref(live);
	}

	/* The WAV header opens, but the first IMA ADPCM block has an invalid step
	   index (89). Decoder errors from the feed must still reach the caller. */
	static const uint8_t bad_block[] = {
	        'R', 'I', 'F', 'F', 56, 0, 0, 0, 'W', 'A', 'V', 'E',
	        'f', 'm', 't', ' ', 20, 0, 0, 0, 0x11, 0, 2, 0, 0x44, 0xac, 0, 0,
	        0x40, 0x32, 1, 0, 16, 0, 4, 0, 2, 0, 9, 0,
	        'd', 'a', 't', 'a', 16, 0, 0, 0,
	        0, 0, 89, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	live = audiod_feed_create(AUDIOD_FEED_BACK + AUDIOD_FEED_LOOKAHEAD + 1, &pcm);
	CHECK(live);
	if (live) {
		before = ev.n;
		CHECK_INT(audiod_feed_put(live, NULL, 0, bad_block, sizeof(bad_block)), 0);
		audiod_feed_end(live);
		CHECK_INT(player_open_feed(p, live, 0, true), 0);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		WAIT_UNTIL(find_event(&ev, AUDIOD_EVT_ERROR, before) >= 0); /* sent after the player is idle */
		e = find_event(&ev, AUDIOD_EVT_ERROR, before);
		CHECK(e >= 0 && ev.m[e].u.error.error == -EBADMSG &&
		        ev.m[e].u.error.where == AUDIOD_AT_DECODE &&
		        ev.m[e].u.error.source == AUDIOD_ERROR_FEED);
		audiod_feed_unref(live);
	}

	struct audiod_feed_info invalid = {0};
	struct audiod_feed *feed = audiod_feed_create(
	        AUDIOD_FEED_BACK + AUDIOD_FEED_LOOKAHEAD + 1, &invalid);
	CHECK(feed);
	if (feed) {
		before = ev.n;
		audiod_feed_end(feed);
		CHECK(player_open_feed(p, feed, 0, true) < 0);
		e = find_event(&ev, AUDIOD_EVT_ERROR, before);
		CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_FEED);
		audiod_feed_unref(feed);
	}
	CHECK_INT(player_open(p, 0, wpath("cache.bin"), 0, true), -EPROTO);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.track == 0);
	CHECK_INT(player_open(p, 2, wpath("a44.wav"), 0, true), -EINVAL);
	CHECK_INT(player_set_volume(p, AUDIOD_VOLUME_MAX + 1), -ERANGE);
	CHECK_INT(player_set_eq(p, AUDIOD_EQ_PRESETS, NULL), -EINVAL);
	CHECK_INT(player_beep(p, AUDIOD_BEEPS), -EINVAL);
	player_destroy(p);
	fakeout_free(&fo);
}

/* Two notes, at 0 and 250 ms, and the end at 500 ms (480 per quarter at 500 ms). */
static const uint8_t two_notes[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0, 'M',
        'T', 'r', 'k', 0, 0, 0, 29, 0, 0xFF, 0x03, 3, 'T', 'w', 'o', 0, 0x90, 60, 100, 0x81, 0x70,
        0x80, 60, 0, 0, 0x90, 62, 100, 0x81, 0x70, 0x80, 62, 0, 0, 0xFF, 0x2F, 0};

/* Events queued while the callback is blocked: when the queue is full the oldest STATE goes,
 * never an ERROR or END; each drop is counted. */
struct gate {
	struct events ev;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool closed, inside;
};

static void gated_event(void *arg, uint16_t type, const struct audiod_msg *m, size_t len) {
	struct gate *g = arg;

	pthread_mutex_lock(&g->mu);
	g->inside = true;
	pthread_cond_broadcast(&g->cv);
	while (g->closed)
		pthread_cond_wait(&g->cv, &g->mu);
	pthread_mutex_unlock(&g->mu);
	on_event(&g->ev, type, m, len);
}

static bool gate_inside(struct gate *g) {
	pthread_mutex_lock(&g->mu);
	bool inside = g->inside;
	pthread_mutex_unlock(&g->mu);
	return inside;
}

static struct player *gated_player;

static void *set_volume_thread(void *arg) {
	player_set_volume(gated_player, (unsigned int)(uintptr_t)arg);
	return NULL;
}

static void *open_missing_thread(void *arg) {
	(void)arg;
	player_open(gated_player, 0, wpath("missing.wav"), 0, true);
	return NULL;
}

static uint32_t events_dropped(void) {
	struct player_stats ps;

	player_get_stats(gated_player, &ps);
	return ps.events_dropped;
}

static void test_player_events(void) {
	enum { SETTERS = 40 };
	struct fakeout fo;
	struct player_config pc = {0};
	pthread_t th[SETTERS + 2];
	static struct gate g;

	fakeout_init(&fo, 640, false);
	steps(pc.step_db10[0]);
	steps(pc.step_db10[1]);
	pc.out = &fakeout_ops;
	pc.out_ctx = &fo;
	pc.offline = true;
	pc.event = gated_event;
	pc.event_arg = &g;
	memset(&g, 0, sizeof(g));
	pthread_mutex_init(&g.ev.mu, NULL);
	pthread_mutex_init(&g.mu, NULL);
	pthread_cond_init(&g.cv, NULL);
	g.closed = true;
	CHECK_INT(player_create(&pc, &gated_player), 0);

	pthread_create(&th[0], NULL, set_volume_thread, (void *)(uintptr_t)1);
	WAIT_UNTIL(gate_inside(&g));
	for (unsigned int i = 1; i <= SETTERS; i++)
		pthread_create(&th[i], NULL, set_volume_thread, (void *)(uintptr_t)(i % 10 + 1));
	WAIT_UNTIL(events_dropped() >= SETTERS - 16);
	uint32_t full = events_dropped();

	CHECK(full >= SETTERS - 16);
	pthread_create(&th[SETTERS + 1], NULL, open_missing_thread, NULL);
	WAIT_UNTIL(events_dropped() >= full + 2);
	pthread_mutex_lock(&g.mu);
	g.closed = false;
	pthread_cond_broadcast(&g.cv);
	pthread_mutex_unlock(&g.mu);
	for (unsigned int i = 0; i < SETTERS + 2; i++)
		pthread_join(th[i], NULL);

	int e = find_event(&g.ev, AUDIOD_EVT_ERROR, 0);

	CHECK(e >= 0);
	CHECK(g.ev.n && g.ev.type[g.ev.n - 1] == AUDIOD_EVT_STATE);
	CHECK(g.ev.n + events_dropped() == SETTERS + 3);
	player_destroy(gated_player);
	fakeout_free(&fo);
}

static int midi_wireless_start(void *ctx, unsigned rate) {
	return wireless_start(ctx, rate, 0, 0);
}

static int midi_connect(void *ctx, unsigned output, unsigned step, const uint16_t *frame) {
	int err = fakeout_ops.midi_start(ctx, output, step, frame);
	wireless = 44100;
	return err;
}

static void test_midi_wireless(void) {
	struct player_out_ops ops = fakeout_ops;
	ops.preferred_rate = wireless_rate;
	ops.wireless_start = midi_wireless_start;
	enum { SBC_44100, SBC_48000, LOST, CONNECT };
	for (unsigned i = SBC_44100; i <= CONNECT; i++) {
		struct fakeout fo;
		struct events ev;
		struct audiod_status st;

		wireless = i == CONNECT ? 0 : i == SBC_44100 ? 44100 : 48000;
		if (i == CONNECT)
			ops.midi_start = midi_connect;
		fakeout_init(&fo, 768, false);
		if (i == LOST)
			fo.fail_write = -ENOTCONN;
		player_ops = &ops;
		struct player *p = make_player(&fo, &ev, true, 0);
		player_ops = &fakeout_ops;
		CHECK_INT(player_open(p, 0, wpath("two.mid"), 0, true), 0);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		player_status(p, &st);
		CHECK(fo.starts == 1 && fo.stops == 1 && fo.rate == wireless);
		CHECK(!fo.running && !fo.midi_running);
		CHECK(fo.midi_starts == (i == CONNECT) && fo.midi_stops == fo.midi_starts);
		if (i == LOST) {
			CHECK(st.state == AUDIOD_PAUSED && fo.n == 0);
		} else {
			CHECK(st.state == AUDIOD_STOPPED && st.position_ms == 500);
			size_t total = fo.n + fo.midi_frames * 2 * (wireless / 50);
			CHECK(total >= wireless && total <= wireless + wireless / 25);
			if (fo.n >= wireless / 5) {
				CHECK(rms(fo.buf, wireless / 10, 2) > 50);
				CHECK(rms(fo.buf + 1, wireless / 10, 2) > 50);
			}
		}
		player_destroy(p);
		fakeout_free(&fo);
		pthread_mutex_destroy(&ev.mu);
	}
	wireless = 0;
}

static void test_player_midi(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;
	char path[512];

	snprintf(path, sizeof(path), "%s", wpath("two.mid"));
	FILE *f = fopen(path, "wb");

	CHECK(f && fwrite(two_notes, 1, sizeof(two_notes), f) == sizeof(two_notes));
	if (f)
		fclose(f);
	make_wav("short.wav", 0.2, 32000, 1);
	fakeout_init(&fo, 640, false);
	p = make_player(&fo, &ev, true, 0);

	/* A file: the synth starts, takes the records (on, off + on, off) and stops at the end. */
	CHECK_INT(player_open(p, 0, path, 0, true), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.format == TAGS_FMT_MIDI && st.duration_ms == 500);
	CHECK_INT(st.position_ms, 500);
	CHECK(fo.midi_starts == 1 && fo.midi_stops == 1 && fo.midi_records == 3);
	CHECK_INT(fo.starts, 0);
	WAIT_UNTIL(find_event(&ev, AUDIOD_EVT_END, 0) >= 0);
	int t = find_event(&ev, AUDIOD_EVT_TRACK, 0), e = find_event(&ev, AUDIOD_EVT_END, 0);

	CHECK(t >= 0 && e > t && ev.m[t].u.track.format == TAGS_FMT_MIDI);
	char got[512];

	player_path(p, got, sizeof(got));
	CHECK(strstr(got, "two.mid") != NULL);

	/* No gapless start into or out of the synth. */
	CHECK_INT(player_open(p, 0, path, 0, false), 0);
	CHECK_INT(player_open(p, 1, wpath("short.wav"), 0, true), -ENOTSUP);

	/* Data, twice over: the records twice, one start. A seek restarts the synth. */
	struct player_midi opt = {.play = true, .loops = 2, .level = 50};

	fo.midi_records = fo.midi_starts = fo.midi_stops = 0;
	CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	CHECK(fo.midi_starts == 1 && fo.midi_stops == 1 && fo.midi_records == 6);
	CHECK_INT(player_midi_level(p, 80), 0);
	opt.play = false;
	opt.loops = 1;
	fo.midi_records = fo.midi_starts = 0;
	CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), 0);
	CHECK_INT(player_seek(p, 300), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_PAUSED && st.position_ms == 300);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	CHECK(fo.midi_starts == 1 && fo.midi_records == 0); /* the second note started before 300 ms */

	/* A beep over the synth is the synth's: notes on its tone channel, no PCM start. Four loops
	 * (2 s) in real time; the beep comes during the first. */
	fo.realtime = true;
	opt.play = true;
	opt.loops = 4;
	fo.midi_records = fo.midi_starts = fo.midi_stops = 0;
	CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), 0);
	nanosleep(&(struct timespec){0, 100 * 1000 * 1000L}, NULL);
	CHECK_INT(player_beep(p, AUDIOD_BEEP_CONFIRM), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	CHECK(fo.midi_starts == 1 && fo.midi_records >= 4 * 3 + 2);
	CHECK_INT(fo.starts, 0);
	fo.realtime = false;

	/* PCM after MIDI uses the PCM output again. */
	CHECK_INT(player_open(p, 0, wpath("short.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	CHECK_INT(fo.starts, 1);

	/* With damaged data nothing opens. The bank was looked for once. */
	unsigned int damaged = ev.n;
	CHECK_INT(player_open_midi(p, (const uint8_t *)"MThd", 4, &opt), -EINVAL);
	e = find_event(&ev, AUDIOD_EVT_ERROR, damaged);
	CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_MIDI);
	CHECK_INT(fo.bank_calls, 1);
	player_destroy(p);
	fakeout_free(&fo);

	/* Without a bank: the first track waits for the search and fails with it (an error event, not
	 * the request's answer); each later one fails at once, without another search. */
	fakeout_init(&fo, 640, false);
	fo.no_bank = true;
	fo.bank_hold = true; /* the search outlasts the open, as on the phone */
	p = make_player(&fo, &ev, true, 0);
	unsigned int before = ev.n;

	CHECK_INT(player_open(p, 0, path, 0, true), 0);
	fakeout_release_bank(&fo);
	WAIT_UNTIL((e = find_event(&ev, AUDIOD_EVT_ERROR, before)) >= 0);
	CHECK(e >= 0 && ev.m[e].u.error.where == AUDIOD_AT_OPEN && ev.m[e].u.error.error == -ENOENT);
	CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_FILE);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED);
	before = ev.n;
	CHECK_INT(player_open(p, 0, path, 0, true), -ENOENT);
	CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), -ENOENT);
	e = find_event(&ev, AUDIOD_EVT_ERROR, before);
	CHECK(e >= 0 && ev.m[e].u.error.where == AUDIOD_AT_OPEN);
	CHECK_INT(fo.bank_calls, 1);
	player_destroy(p);
	fakeout_free(&fo);
}

/* The bank search ends while the first MIDI track waits for the decoder of the song before it. */
static void *end_search(void *arg) {
	struct fakeout *fo = arg;

	WAIT_UNTIL(__atomic_load_n(&fo->bank_calls, __ATOMIC_SEQ_CST));
	sleep_ms(100); /* the open waits now */
	fakeout_release_bank(fo);
	sleep_ms(100); /* and the search has ended */
	ctl_hold(false);
	return NULL;
}

static void test_player_midi_bank(void) {
	struct fakeout fo;
	struct events ev;
	struct audiod_status st;
	const struct player_midi opt = {.play = true, .loops = 1, .level = 100};

	dec_register(&ctl_backend);
	for (unsigned int none = 0; none < 2; none++) {
		fakeout_init(&fo, 640, false);
		fo.bank_hold = true;
		fo.no_bank = none;
		struct player *p = make_player(&fo, &ev, true, 0);
		pthread_t th;

		ctl_hold(true);
		CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, false), 0);
		WAIT_UNTIL(ctl_held());
		pthread_create(&th, NULL, end_search, &fo);
		CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), none ? -ENOENT : 0);
		pthread_join(th, NULL);
		CHECK_INT(player_wait_idle(p, 5000), 0);
		CHECK_INT(fo.midi_records, none ? 0 : 3);
		player_status(p, &st);
		CHECK(st.state == AUDIOD_STOPPED && (st.track == 0) == none);
		CHECK((find_event(&ev, AUDIOD_EVT_ERROR, 0) >= 0) == none);
		CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		CHECK(fo.n / 2 >= 66150);
		player_destroy(p);
		fakeout_free(&fo);
	}
	dec_unregister(&ctl_backend);
}

/* An output without a DSP synth has no MIDI: data and files fail to open, nothing starts. */
static void test_player_no_synth(void) {
	struct player_out_ops ops = fakeout_ops;
	struct player_config pc = {0};
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;

	ops.midi_bank = NULL;
	ops.midi_start = NULL;
	ops.midi_write = NULL;
	ops.midi_stop = NULL;
	fakeout_init(&fo, 640, false);
	steps(pc.step_db10[0]);
	steps(pc.step_db10[1]);
	pc.out = &ops;
	pc.out_ctx = &fo;
	pc.offline = true;
	pc.event = on_event;
	pc.event_arg = &ev;
	memset(&ev, 0, sizeof(ev));
	pthread_mutex_init(&ev.mu, NULL);
	CHECK_INT(player_create(&pc, &p), 0);

	struct player_midi opt = {.play = true, .loops = 1, .level = 100};

	CHECK_INT(player_open_midi(p, two_notes, sizeof(two_notes), &opt), -ENOTSUP);
	int e = find_event(&ev, AUDIOD_EVT_ERROR, 0);

	CHECK(e >= 0 && ev.m[e].u.error.source == AUDIOD_ERROR_MIDI);
	unsigned int before = ev.n;

	CHECK(player_open(p, 0, wpath("two.mid"), 0, true) != 0 ||
	        find_event(&ev, AUDIOD_EVT_ERROR, before) >= 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED);
	CHECK(fo.starts == 0 && fo.midi_starts == 0 && fo.bank_calls == 0);
	player_destroy(p);
	fakeout_free(&fo);
}

static void test_player_gapless(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	int16_t *out;
	size_t n;

	make_wav("b44.wav", 0.7, 44100, 2);
	make_wav("c22m.wav", 0.5, 22050, 1);
	make_wav("d48.wav", 0.4, 48000, 2);
	fakeout_init(&fo, 640, false);
	p = make_player(&fo, &ev, true, 0);

	/* a then b, both 44.1 kHz stereo: b follows without a sample missing or added. */
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, false), 0);
	CHECK_INT(player_open(p, 1, wpath("b44.wav"), 0, false), 0);
	struct audiod_status st;

	player_status(p, &st);
	CHECK(st.has_next);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 66150 + 30870 && n < 66150 + 30870 + 320);
	same_signal(out, 0, 66150, 44100, 2, "gapless a");
	if (n >= 66150 + 30870)
		same_signal(out + 2 * 66150, 0, 30870, 44100, 2, "gapless b");
	free(out);
	CHECK(fo.starts == 1);
	int e = find_event(&ev, AUDIOD_EVT_END, 0),
	    t = find_event(&ev, AUDIOD_EVT_TRACK, (unsigned int)e);

	CHECK(e >= 0 && ev.m[e].u.end.track == 1 && ev.m[e].u.end.next_started == 1);
	CHECK(t > e && ev.m[t].u.track.track == 2 && ev.m[t].u.track.gapless == 1);
	e = find_event(&ev, AUDIOD_EVT_END, (unsigned int)e + 1);
	CHECK(e >= 0 && ev.m[e].u.end.track == 2 && !ev.m[e].u.end.next_started);

	/* A late preload for the song that just ended must not restart playback. */
	CHECK_INT(player_open(p, 1, wpath("a44.wav"), 2, false), -ECANCELED);
	player_status(p, &st);
	CHECK(st.track == 2 && st.state == AUDIOD_STOPPED && !st.has_next);

	/* 22.05 kHz mono follows at 44.1 kHz (resampled, so not bit-exact), then 48 kHz: the
	 * output restarts at the new rate. */
	fo.n = 0;
	CHECK_INT(player_open(p, 0, wpath("c22m.wav"), 0, false), 0);
	CHECK_INT(player_open(p, 1, wpath("d48.wav"), 0, false), 0);
	unsigned int starts = fo.starts;

	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	CHECK(fo.starts == starts + 2);
	CHECK(fo.start_rate[starts] == 44100 && fo.start_rate[starts + 1] == 48000);
	n = fakeout_take(&fo, &out) / 2;
	size_t second = fo.start_at[starts + 1] / 2;

	CHECK(second >= 22050 - 100 && second <= 22050 + 320);
	for (size_t i = 0; i < second; i++)
		if (out[2 * i] != out[2 * i + 1]) {
			fprintf(stderr, "mono track not upmixed at %zu\n", i);
			failures++;
			break;
		}
	if (n > second + 19200)
		same_signal(out + 2 * second, 0, 19200, 48000, 2, "after rate change");
	free(out);

	/* The next track arrives after the current one was decoded to its end, but before the
	 * output got there: it still follows without a gap. */
	fo.n = 0;
	CHECK_INT(player_open(p, 0, wpath("b44.wav"), 0, false), 0);
	sleep_ms(300); /* decoded into the ring, not played */
	CHECK_INT(player_open(p, 1, wpath("a44.wav"), 0, false), 0);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 30870 + 66150);
	same_signal(out, 0, 30870, 44100, 2, "late next, first");
	if (n >= 30870 + 66150)
		same_signal(out + 2 * 30870, 0, 66150, 44100, 2, "late next, second");
	free(out);

	/* Removing the last queue entry while paused must keep the preceding track's
	 * exact samples, including when its successor has already entered the ring. */
	for (unsigned int i = 0; i < 2; i++) {
		fo.n = 0;
		CHECK_INT(player_open(p, 0, wpath(i ? "b44.wav" : "a44.wav"), 0, false), 0);
		if (i)
			sleep_ms(300);
		CHECK_INT(player_open(p, 1, wpath("d48.wav"), 0, false), 0);
		player_status(p, &st);
		CHECK(st.has_next);
		CHECK_INT(player_cancel_next(p, st.track - 1), 0);
		player_status(p, &st);
		CHECK(st.has_next);
		CHECK_INT(player_cancel_next(p, st.track), 0);
		player_status(p, &st);
		CHECK(!st.has_next && st.state == AUDIOD_PAUSED);
		CHECK_INT(player_play(p), 0);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		n = fakeout_take(&fo, &out) / 2;
		size_t frames = i ? 30870 : 66150;
		CHECK(n >= frames && n < frames + 320);
		if (n >= frames)
			same_signal(out, 0, frames, 44100, 2, "cancel next");
		free(out);
	}

	/* Replace audio already decoded ahead of a paused track. */
	fo.n = 0;
	player_reset_stats(p);
	CHECK_INT(player_open(p, 0, wpath("b44.wav"), 0, false), 0);
	struct player_stats stats;
	CHECK_INT(player_open(p, 1, wpath("d48.wav"), 0, false), 0);
	WAIT_UNTIL((player_get_stats(p, &stats), stats.decoded_frames >= 30870 + 19200));
	CHECK_INT(player_open(p, 1, wpath("a44.wav"), 0, false), 0);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 30870 + 66150 && n < 30870 + 66150 + 320);
	if (n >= 30870 + 66150) {
		same_signal(out, 0, 30870, 44100, 2, "replace next, first");
		same_signal(out + 2 * 30870, 0, 66150, 44100, 2, "replace next, second");
	}
	free(out);

	/* Stop drops both tracks. */
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, false), 0);
	CHECK_INT(player_open(p, 1, wpath("b44.wav"), 0, false), 0);
	CHECK_INT(player_stop(p), 0);
	player_status(p, &st);
	CHECK(st.state == AUDIOD_STOPPED && st.track == 0 && !st.has_next);
	player_destroy(p);
	fakeout_free(&fo);
}

/* A request during the 2 s fill waits for the chunk in the decoder, not for a full ring (about 77
 * chunks, 10 ms each here). */
#define CHUNKS_MAX 8
static void test_player_waits(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;
	struct player_stats ps;
	int16_t *out;

	make_wav("w8.wav", 8.0, 44100, 2);
	make_wav("w1.wav", 1.0, 44100, 2);
	dec_register(&ctl_backend);
	ctl.delay_us = 10000;
	fakeout_init(&fo, 640, false);
	p = make_player(&fo, &ev, true, 0);
	static const char *const what[] = {"stop", "seek", "open", "open next", "cancel next"};

	for (unsigned int i = 0; i < 5; i++) {
		CHECK_INT(player_open(p, 0, wpath("w8.wav"), 0, false), 0);
		if (i == 4)
			CHECK_INT(player_open(p, 1, wpath("w1.wav"), 0, false), 0);
		player_status(p, &st);
		unsigned int from = ctl_decodes();

		WAIT_UNTIL(ctl_decodes() >= from + 3);
		from = ctl_decodes();
		CHECK_INT(i == 0   ? player_stop(p)
		          : i == 1 ? player_seek(p, 1000)
		          : i == 2 ? player_open(p, 0, wpath("w1.wav"), 0, false)
		          : i == 3 ? player_open(p, 1, wpath("w1.wav"), 0, false)
		                   : player_cancel_next(p, st.track),
		        0);
		unsigned int chunks = ctl_decodes() - from;

		if (chunks > CHUNKS_MAX) {
			fprintf(stderr, "%s waited for %u chunks\n", what[i], chunks);
			failures++;
		}
	}
	player_destroy(p);
	fakeout_free(&fo);

	/* Requests that wait again and again, and status queries, don't starve the decoder. */
	fakeout_init(&fo, 640, true);
	p = make_player(&fo, &ev, false, 0);
	CHECK_INT(player_open(p, 0, wpath("w8.wav"), 0, true), 0);
	player_status(p, &st);
	uint32_t track = st.track;
	unsigned int rounds = 0;

	for (long until = now_ms() + 1500; now_ms() < until; rounds++) {
		CHECK_INT(player_open(p, 1, wpath("w1.wav"), 0, false), 0);
		CHECK_INT(player_cancel_next(p, track), 0);
		for (unsigned int i = 0; i < 5; i++)
			player_status(p, &st);
	}
	CHECK(rounds > 20);
	CHECK_INT(player_wait_idle(p, 30000), 0);
	player_get_stats(p, &ps);
	CHECK_INT(ps.underruns, 0);
	size_t n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 352800);
	if (n >= 352800)
		same_signal(out, 0, 352800, 44100, 2, "many waits");
	free(out);
	player_destroy(p);
	fakeout_free(&fo);
	ctl.delay_us = 0;
	dec_unregister(&ctl_backend);
}

/* A seek while the decoder is in the preloaded track goes back to the one that is heard, and the
 * next one still follows; if it can't be rewound, the end is told as without a next track. */
static void test_player_seek_back(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;
	struct player_stats ps;
	int16_t *out;

	dec_register(&ctl_backend);
	fakeout_init(&fo, 640, false);
	p = make_player(&fo, &ev, true, 0);
	/* 0: both seeks work. 1: the next track can't be rewound. 2: the seek itself fails. */
	for (unsigned int i = 0; i < 3; i++) {
		fo.n = 0;
		player_reset_stats(p);
		unsigned int from = ev.n;

		CHECK_INT(player_open(p, 0, wpath("b44.wav"), 0, false), 0);
		CHECK_INT(player_open(p, 1, wpath("a44.wav"), 0, false), 0);
		WAIT_UNTIL((player_get_stats(p, &ps), ps.decoded_frames >= 30870 + 8192));
		ctl.fail_ms = i == 0 ? -1 : i == 1 ? 0 : 200;
		CHECK_INT(player_seek(p, 200) == 0, i != 2);
		ctl.fail_ms = -1;
		player_status(p, &st);
		CHECK(st.state == AUDIOD_PAUSED && st.has_next == (i != 1));
		CHECK_INT(st.position_ms, i == 2 ? 0 : 200);
		uint32_t track = st.track;

		CHECK_INT(player_play(p), 0);
		CHECK_INT(player_wait_idle(p, 20000), 0);
		size_t n = fakeout_take(&fo, &out) / 2, skip = i == 2 ? 0 : 8820, first = 30870 - skip;
		size_t want = first + (i == 1 ? 0 : 66150);

		CHECK(n >= want && n < want + 320);
		if (n >= want) {
			same_signal(out, skip, first, 44100, 2, "seek back, first");
			if (i != 1)
				same_signal(out + 2 * first, 0, 66150, 44100, 2, "seek back, next");
		}
		free(out);
		WAIT_UNTIL((player_status(p, &st), find_event(&ev, AUDIOD_EVT_END, from) >= 0));
		int e = find_event(&ev, AUDIOD_EVT_END, from);

		CHECK(e >= 0 && ev.m[e].u.end.track == track && ev.m[e].u.end.next_started == (i != 1));
		CHECK_INT(find_event(&ev, AUDIOD_EVT_ERROR, from), -1);
	}
	player_destroy(p);
	fakeout_free(&fo);
	dec_unregister(&ctl_backend);
}

/* A UI that always has work: what the decoder starts below it stands still until the output thread
 * lifts it. The UI comes in 8 ms before the decoder has dropped, when the output may already look. */
static struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool on;
	int prio;
	unsigned int held, never;
} busy_ui = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, 0, 0, 0};

int pthread_setschedprio(pthread_t thread, int prio) {
	bool drops = busy_ui.on && pthread_equal(thread, pthread_self()) && prio < AUDIOD_PRIO_DECODE;

	if (drops)
		nanosleep(&(struct timespec){.tv_nsec = 8000000}, NULL);
	pthread_mutex_lock(&busy_ui.mu);
	busy_ui.prio = prio;
	pthread_cond_broadcast(&busy_ui.cv);
	if (drops) {
		struct timespec end;
		int err = 0;

		clock_gettime(CLOCK_REALTIME, &end);
		end.tv_sec += 10;
		busy_ui.held++;
		while (busy_ui.prio == prio && !err)
			err = pthread_cond_timedwait(&busy_ui.cv, &busy_ui.mu, &end);
		if (err) {
			busy_ui.never++;
			busy_ui.on = false; /* the rest of the song without it */
		}
	}
	pthread_mutex_unlock(&busy_ui.mu);
	return 0;
}

/* A headset that is sent 250 ms ahead. */
static struct lead ear;
static atomic_uint ear_until;
static atomic_bool ear_stopped;  /* its radio stands still, */
static atomic_uint ear_room;     /* and that many blocks still find a place */
static atomic_uint ear_back; /* the decoder's calls when the sound went on after a gap */

static uint64_t mono_ns(void) {
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static uint32_t ear_ahead(void *ctx) {
	int32_t left = (int32_t)(atomic_load(&ear_until) - (uint32_t)(mono_ns() / 1000000));

	(void)ctx;
	return left > 0 ? (uint32_t)left : 0;
}

static int ear_start(void *ctx, unsigned int rate, unsigned int output, unsigned int step) {
	lead_start(&ear, mono_ns(), LEAD_NS);
	return fakeout_ops.start(ctx, rate, output, step);
}

static int ear_write(void *ctx, const int16_t *s, size_t n) {
	if (atomic_load(&ear_room))
		atomic_fetch_sub(&ear_room, 1);
	else
		while (atomic_load(&ear_stopped))
			sleep_ms(1);
	int err = fakeout_ops.write(ctx, s, n);
	uint32_t gaps = ear.gaps;
	uint64_t wait = lead_sent(&ear, mono_ns(), (uint64_t)n * 500000000u / 44100);

	if (ear.gaps != gaps)
		atomic_store(&ear_back, ctl_decodes());
	atomic_store(&ear_until, (unsigned int)(lead_until(&ear) / 1000000));
	if (wait)
		nanosleep(&(struct timespec){.tv_nsec = (long)wait}, NULL);
	return err;
}

static bool ear_full(void *ctx) {
	(void)ctx;
	return atomic_load(&ear_stopped) && !atomic_load(&ear_room);
}

static void ear_ops(struct player_out_ops *ops) {
	*ops = fakeout_ops;
	ops->start = ear_start;
	ops->write = ear_write;
	ops->ahead_ms = ear_ahead;
	ops->full = ear_full;
	ops->preferred_rate = wireless_rate;
}

static void test_player_busy_ui(void) {
	struct fakeout fo;
	struct events ev;
	struct player_config pc = {0};
	struct player *p;

	make_wav("busy.wav", 3.0, 44100, 2);
	fakeout_init(&fo, 640, true);
	memset(&ev, 0, sizeof(ev));
	pthread_mutex_init(&ev.mu, NULL);
	pc.out = &fakeout_ops;
	pc.out_ctx = &fo;
	pc.priorities = true;
	pc.event = on_event;
	pc.event_arg = &ev;
	CHECK_INT(player_create(&pc, &p), 0);
	busy_ui.on = true;
	CHECK_INT(player_open(p, 0, wpath("busy.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 60000), 0);
	busy_ui.on = false;
	CHECK(busy_ui.held > 20);
	CHECK_INT(busy_ui.never, 0);
	player_destroy(p);
	fakeout_free(&fo);
}

/* While the radio stands still, what the headset will want at once is decoded, busy UI or not. */
static void test_headset_busy_ui(void) {
	struct player_out_ops ops;
	struct fakeout fo;
	struct events ev = {0};
	struct player_stats ps;
	struct player *p;

	ear_ops(&ops);
	wireless = 44100;
	make_wav("busy.wav", 8.0, 44100, 2);
	fakeout_init(&fo, 640, false);
	pthread_mutex_init(&ev.mu, NULL);
	const struct player_config pc = {.out = &ops,
	        .out_ctx = &fo,
	        .priorities = true,
	        .event = on_event,
	        .event_arg = &ev};
	CHECK_INT(player_create(&pc, &p), 0);
	busy_ui.held = busy_ui.never = 0;
	CHECK_INT(player_open(p, 0, wpath("busy.wav"), 0, true), 0);
	WAIT_UNTIL((player_get_stats(p, &ps), ps.output_frames > 22050));
	busy_ui.on = true;
	WAIT_UNTIL((player_get_stats(p, &ps), ps.decoded_frames < ps.output_frames + 44100 * 4 / 10));
	atomic_store(&ear_room, 2);
	atomic_store(&ear_stopped, true);
	WAIT_UNTIL((player_get_stats(p, &ps), ps.decoded_frames > ps.output_frames + 44100 * 6 / 10));
	CHECK(busy_ui.on && busy_ui.held);
	CHECK_INT(busy_ui.never, 0);
	atomic_store(&ear_stopped, false);
	CHECK_INT(player_wait_idle(p, 60000), 0);
	busy_ui.on = false;
	CHECK_INT(busy_ui.never, 0);
	player_destroy(p);
	fakeout_free(&fo);
	wireless = 0;
}

static uint32_t headset_full(void *ctx) {
	(void)ctx;
	return 250;
}

/* The decoder stands still until the headset has run dry, and is slow after that. Nothing goes out until
 * there is enough to go on with, and what goes out is the song without silence in it. */
static void test_headset_dry(void) {
	struct player_out_ops ops;
	struct fakeout fo;
	struct events ev;
	struct player_stats ps;
	int16_t *out;

	ear_ops(&ops);
	wireless = 44100;
	make_wav("dry.wav", 6.0, 44100, 2);
	dec_register(&ctl_backend);
	fakeout_init(&fo, 640, false);
	player_ops = &ops;
	struct player *p = make_player(&fo, &ev, false, 1000);
	player_ops = &fakeout_ops;
	CHECK_INT(player_open(p, 0, wpath("dry.wav"), 0, true), 0);
	WAIT_UNTIL((player_get_stats(p, &ps), ps.output_frames > 44100));
	ctl_hold(true);
	WAIT_UNTIL(ctl_held());
	WAIT_UNTIL(!ear_ahead(NULL));
	sleep_ms(300);
	atomic_store(&ear_back, 0);
	ctl.delay_us = 10000;
	unsigned int from = ctl_decodes();
	ctl_hold(false);
	WAIT_UNTIL(atomic_load(&ear_back));
	/* The chunk that was held, and more until it is 200 ms; a chunk has 46 ms. */
	CHECK(atomic_load(&ear_back) >= from + 4);
	ctl.delay_us = 0;
	CHECK_INT(player_wait_idle(p, 30000), 0);
	player_get_stats(p, &ps);
	CHECK(ps.underruns >= 1 && ps.underrun_ms >= 300);
	size_t n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 264600);
	if (n >= 264600)
		same_signal(out, 0, 264600, 44100, 2, "a headset that ran dry");
	free(out);
	player_destroy(p);
	fakeout_free(&fo);
	dec_unregister(&ctl_backend);
	wireless = 0;
}

static void test_player_realtime(void) {
	struct fakeout fo;
	struct events ev;
	struct player *p;
	struct audiod_status st;
	struct player_stats ps;
	struct stall hk = {0};
	int16_t *out;
	size_t n;

	/* Pause and resume in real time: the output is the file, nothing lost or repeated. */
	fakeout_init(&fo, 640, true);
	p = make_player(&fo, &ev, false, 0);
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
	WAIT_UNTIL((player_status(p, &st), st.position_ms >= 200));
	uint32_t seen = st.position_ms;

	CHECK_INT(player_pause(p), 0);
	WAIT_UNTIL((player_status(p, &st), st.state == AUDIOD_PAUSED && !fo.running));
	CHECK(st.state == AUDIOD_PAUSED && st.position_ms >= 200 && st.position_ms <= seen + 500);
	CHECK(!fo.running);
	uint32_t at = st.position_ms;

	sleep_ms(200);
	player_status(p, &st);
	CHECK(st.position_ms == at);
	CHECK_INT(player_play(p), 0);
	CHECK_INT(player_wait_idle(p, 20000), 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 66150);
	same_signal(out, 0, 66150, 44100, 2, "pause and resume");
	free(out);
	CHECK(fo.starts == 2);
	player_get_stats(p, &ps);
	CHECK_INT(ps.underruns, 0);

	/* Beeps: mixed while playing; on their own when stopped (the output starts, then stops). */
	fo.n = 0;
	unsigned int starts = fo.starts;

	CHECK_INT(player_beep(p, AUDIOD_BEEP_CONFIRM), 0);
	CHECK_INT(player_wait_idle(p, 5000), 0);
	CHECK(fo.starts == starts + 1 && fo.start_rate[starts] == 44100 && !fo.running);
	if (fo.starts != starts + 1 || fo.start_rate[starts] != 44100 || fo.running)
		fprintf(stderr, "beep: starts %u -> %u, rate %u, running %d\n", starts, fo.starts,
		        fo.start_rate[starts], fo.running);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 44100 * 140 / 1000 && n < 44100 * 300 / 1000);
	CHECK(rms(out, n, 2) > 500);
	free(out);
	player_destroy(p);
	fakeout_free(&fo);

	/* The phone's key click: the output's own generator (the stock's PMIC key-click generator),
	 * not the software beep. The output never starts for it, and other beeps are as before. */
	struct click_out co;
	memset(&co, 0, sizeof(co));
	fo = (struct fakeout){0};
	fakeout_init(&fo, 640, false);
	co.fo = &fo;
	struct player_out_ops cops = fakeout_ops;
	cops.start = c_start;
	cops.block = c_block;
	cops.write = c_write;
	cops.stop = c_stop;
	cops.key_click = c_key_click;
	struct player_config cc = {0};

	steps(cc.step_db10[0]);
	steps(cc.step_db10[1]);
	cc.out = &cops;
	cc.out_ctx = &co;
	cc.event = on_event;
	cc.event_arg = &ev;
	p = NULL;
	CHECK_INT(player_create(&cc, &p), 0);
	starts = fo.starts;
	CHECK_INT(player_beep(p, AUDIOD_BEEP_KEY), 0);
	CHECK_INT(player_wait_idle(p, 5000), 0);
	CHECK_INT(co.clicks, 1);
	CHECK(fo.starts == starts && !fo.n);
	CHECK_INT(player_beep(p, AUDIOD_BEEP_CONFIRM), 0);
	CHECK_INT(player_wait_idle(p, 5000), 0);
	CHECK_INT(co.clicks, 1);
	CHECK(fo.starts == starts + 1);
	player_destroy(p);
	fakeout_free(&fo);

	/* An output without a key click (-ENOTSUP): asked once, then every key beep is the
	 * software's. */
	memset(&co, 0, sizeof(co));
	fo = (struct fakeout){0};
	fakeout_init(&fo, 640, false);
	co.fo = &fo;
	cops.key_click = c_no_click;
	p = NULL;
	CHECK_INT(player_create(&cc, &p), 0);
	starts = fo.starts;
	for (int i = 0; i < 2; i++) {
		CHECK_INT(player_beep(p, AUDIOD_BEEP_KEY), 0);
		CHECK_INT(player_wait_idle(p, 5000), 0);
	}
	CHECK_INT(co.clicks, 1);
	CHECK_INT(fo.starts, starts + 2);
	player_destroy(p);
	fakeout_free(&fo);

	/* A 1.2 s storage stall 4 s into a 44.1 kHz stereo WAV (176 kB/s), after the buffers have
	 * filled (about 1.4 s of read-ahead and 2 s of PCM): they ride it out. */
	make_wav("long.wav", 8.0, 44100, 2);
	fakeout_init(&fo, 640, true);
	p = make_player(&fo, &ev, false, 0);
	hk.at = 4 * 176400;
	hk.ms = 1200;
	player_set_read_hook(p, stall_hook, &hk);
	CHECK_INT(player_open(p, 0, wpath("long.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 30000), 0);
	CHECK(hk.done);
	player_get_stats(p, &ps);
	CHECK_INT(ps.underruns, 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 352800);
	same_signal(out, 0, 352800, 44100, 2, "stall");
	free(out);
	player_destroy(p);
	fakeout_free(&fo);

	/* A 4 s stall is longer than the buffers: underruns, counted, and playback goes on. */
	fakeout_init(&fo, 640, true);
	p = make_player(&fo, &ev, false, 0);
	memset(&hk, 0, sizeof(hk));
	hk.at = 4 * 176400;
	hk.ms = 4000;
	player_set_read_hook(p, stall_hook, &hk);
	CHECK_INT(player_open(p, 0, wpath("long.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 30000), 0);
	player_get_stats(p, &ps);
	CHECK(hk.done && ps.underruns > 0 && ps.underrun_ms > 200);
	printf("4 s stall: %u underruns, %u ms of silence\n", ps.underruns, ps.underrun_ms);
	player_destroy(p);
	fakeout_free(&fo);

	/* The same while a headset still has sound: the block comes late, not silent. */
	struct player_out_ops full = fakeout_ops;

	full.ahead_ms = headset_full;
	fakeout_init(&fo, 640, true);
	player_ops = &full;
	p = make_player(&fo, &ev, false, 0);
	player_ops = &fakeout_ops;
	memset(&hk, 0, sizeof(hk));
	hk.at = 4 * 176400;
	hk.ms = 4000;
	player_set_read_hook(p, stall_hook, &hk);
	CHECK_INT(player_open(p, 0, wpath("long.wav"), 0, true), 0);
	CHECK_INT(player_wait_idle(p, 30000), 0);
	player_get_stats(p, &ps);
	CHECK(hk.done);
	CHECK_INT(ps.underruns, 0);
	n = fakeout_take(&fo, &out) / 2;
	CHECK(n >= 352800);
	same_signal(out, 0, 352800, 44100, 2, "stall, headset");
	free(out);
	player_destroy(p);
	fakeout_free(&fo);

	/* The output refusing to start pauses playback with an error. */
	fakeout_init(&fo, 640, true);
	fo.fail_start = -EIO;
	p = make_player(&fo, &ev, false, 0);
	CHECK_INT(player_open(p, 0, wpath("a44.wav"), 0, true), 0);
	WAIT_UNTIL((player_status(p, &st), st.state == AUDIOD_PAUSED));
	CHECK(st.state == AUDIOD_PAUSED);
	int e = find_event(&ev, AUDIOD_EVT_ERROR, 0);

	CHECK(e >= 0 && ev.m[e].u.error.where == AUDIOD_AT_OUTPUT && ev.m[e].u.error.error == -EIO);
	player_destroy(p);
	fakeout_free(&fo);
}

/* --- Service over the bus -------------------------------------------------------------------- */

static int accessory_now = AUDIOD_OUT_SPEAKER;

static int accessory(void *ctx) {
	(void)ctx;
	return __atomic_load_n(&accessory_now, __ATOMIC_SEQ_CST);
}

static void set_accessory(int v) {
	__atomic_store_n(&accessory_now, v, __ATOMIC_SEQ_CST);
}

/* The headset's own lines, whatever accessory() makes of them. */
static int headset_now = AUDIOD_HEADSET_GONE;

static enum audiod_headset headset(void *ctx) {
	(void)ctx;
	return (enum audiod_headset)__atomic_load_n(&headset_now, __ATOMIC_SEQ_CST);
}

static void set_headset(enum audiod_headset h) {
	__atomic_store_n(&headset_now, h, __ATOMIC_SEQ_CST);
}

/* The next AUDIOD_EVT_BUTTON's value within ms, or -1. */
static int button(struct bus *b, long ms) {
	for (long until = now_ms() + ms; now_ms() < until;) {
		struct bus_msg ev;

		if (bus_recv(b, &ev, 20) >= 0 && ev.h.type == AUDIOD_EVT_BUTTON)
			return (int)((const struct audiod_msg *)ev.data)->u.value;
	}
	return -1;
}

static int call(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *st) {
	return audiod_client_call(b, type, m, len, st, CALL_MS);
}

static struct audiod_status status(struct bus *b) {
	struct audiod_status st = {0};

	CHECK_INT(call(b, AUDIOD_REQ_STATUS, NULL, 0, &st), 0);
	return st;
}

static bool connected, routed;
static bool hold_service, service_held;

/* The service asks for the call after each message it takes, before it handles it. */
static bool active_call(void) {
	while (__atomic_load_n(&hold_service, __ATOMIC_SEQ_CST)) {
		__atomic_store_n(&service_held, true, __ATOMIC_SEQ_CST);
		sleep_ms(1);
	}
	__atomic_store_n(&service_held, false, __ATOMIC_SEQ_CST);
	return __atomic_load_n(&connected, __ATOMIC_SEQ_CST);
}

/* As telephony's event does, which wakes the service. */
static void connect_call(struct bus *b, bool on) {
	__atomic_store_n(&connected, on, __ATOMIC_SEQ_CST);
	bus_send(b, BUS_EP_AUDIOD, AUDIOD_REQ_STATUS, NULL, 0);
}

static bool dialling; /* a call that isn't connected */

static bool live_call(void) {
	return __atomic_load_n(&dialling, __ATOMIC_SEQ_CST);
}

static bool voice_running(void) {
	return __atomic_load_n(&routed, __ATOMIC_SEQ_CST);
}

static unsigned int voice_level, voice_output, voice_muted;

static bool mic_on;
static unsigned int voice_starts, voice_fails; /* routes asked for; how many of the next ones fail */

static int voice_route(void *ctx, const struct player_voice *v) {
	const unsigned int level = v->level;
	struct fakeout *fo = ctx;

	CHECK(!fo->running && !fo->midi_running);
	CHECK(!level || !__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST)); /* a recorder in the DSP is out of it */
	CHECK(voice_running() || level);
	if (level) {
		__atomic_fetch_add(&voice_starts, 1, __ATOMIC_SEQ_CST);
		if (__atomic_load_n(&voice_fails, __ATOMIC_SEQ_CST)) {
			__atomic_fetch_sub(&voice_fails, 1, __ATOMIC_SEQ_CST);
			__atomic_store_n(&routed, false, __ATOMIC_SEQ_CST);
			return -EIO;
		}
	}
	__atomic_store_n(&voice_level, level, __ATOMIC_SEQ_CST);
	__atomic_store_n(&voice_output, v->output, __ATOMIC_SEQ_CST);
	__atomic_store_n(&voice_muted, v->muted, __ATOMIC_SEQ_CST);
	__atomic_store_n(&routed, level != 0, __ATOMIC_SEQ_CST);
	return 0;
}

static struct player_tone tone_heard;  /* the last one started */
static unsigned int tones, tone_state; /* 0 silent, 1 plays, 2 has ended by itself */

static int tone_out(void *ctx, const struct player_tone *t) {
	struct fakeout *fo = ctx;

	if (!t) {
		__atomic_store_n(&tone_state, 0, __ATOMIC_SEQ_CST);
		return 0;
	}
	CHECK(!fo->running && !fo->midi_running);
	CHECK(!__atomic_load_n(&tone_state, __ATOMIC_SEQ_CST));
	tone_heard = *t;
	__atomic_fetch_add(&tones, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&tone_state, 1, __ATOMIC_SEQ_CST);
	return 0;
}

/* A second of 440 Hz, and one that is over at once. */
static int stock_tone(unsigned int n, const uint8_t **data, size_t *size) {
	static const uint8_t files[2][12] = {{'S', 'R', 'T', 'F', 0, 0, 4, 0, 0xB8, 1, 0xE8, 3},
	        {'S', 'R', 'T', 'F', 0, 0, 4, 0, 0xB8, 1, 1, 0}};

	if (!n || n > 2)
		return -ENOENT;
	*data = files[n - 1];
	*size = sizeof(files[0]);
	return 0;
}

static bool tone_active(void *ctx) {
	(void)ctx;
	return __atomic_load_n(&tone_state, __ATOMIC_SEQ_CST) == 1;
}

static int call_volume(struct bus *ui, int level, int delta) {
	struct audiod_msg m = {.u.volume = {.level = (int8_t)level, .delta = (int8_t)delta, .call = 1}};

	return call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL);
}

/* speaker and muted: 1, 0 or -1 for as it is. */
static int call_switch(struct bus *ui, int speaker, int muted, struct audiod_status *st) {
	struct audiod_msg m = {.u.call = {(int8_t)speaker, (int8_t)muted}};

	return call(ui, AUDIOD_REQ_CALL, &m, sizeof(m.u.call), st);
}

static bool voice_is(unsigned int output, bool muted) {
	return voice_running() && __atomic_load_n(&voice_output, __ATOMIC_SEQ_CST) == output &&
	       __atomic_load_n(&voice_muted, __ATOMIC_SEQ_CST) == muted;
}

static unsigned int mic_starts, mic_stop_ms;

static unsigned int mic_output;

static int mic_start(void *ctx, unsigned int rate, unsigned int output) {
	(void)ctx;
	__atomic_store_n(&mic_output, output, __ATOMIC_SEQ_CST);
	CHECK(rate == 8000 && !__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	__atomic_fetch_add(&mic_starts, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&mic_on, true, __ATOMIC_SEQ_CST);
	return 0;
}

static bool mic_on_output(unsigned int output) {
	return __atomic_load_n(&mic_on, __ATOMIC_SEQ_CST) &&
	       __atomic_load_n(&mic_output, __ATOMIC_SEQ_CST) == output;
}

static int mic_read(void *ctx, int16_t *pcm, size_t cap, uint64_t *t_us, unsigned int timeout_ms) {
	(void)ctx;
	(void)timeout_ms;
	sleep_ms(2);
	memset(pcm, 0, cap * sizeof(*pcm));
	*t_us = (uint64_t)now_ms() * 1000;
	return (int)cap;
}

static int mic_stop(void *ctx) {
	(void)ctx;
	sleep_ms(mic_stop_ms);
	__atomic_store_n(&mic_on, false, __ATOMIC_SEQ_CST);
	return 0;
}

/* A wireless headset, as out_dsp.c: while connected it takes every start at its rate. */
static unsigned sink;        /* its rate, 0: none */
static bool sink_off;        /* "local" */
static bool sink_playing;    /* the last start went there */
static bool sink_back;       /* the user asked for its going */
static bool no_player;       /* no memory for another player */

int __real_player_create(const struct player_config *cfg, struct player **out);
int __wrap_player_create(const struct player_config *cfg, struct player **out);
int __wrap_player_create(const struct player_config *cfg, struct player **out) {
	*out = NULL;
	return __atomic_load_n(&no_player, __ATOMIC_SEQ_CST) ? -ENOMEM : __real_player_create(cfg, out);
}

static unsigned sink_preferred(void) {
	return __atomic_load_n(&sink_off, __ATOMIC_SEQ_CST) ? 0 : __atomic_load_n(&sink, __ATOMIC_SEQ_CST);
}

static void sink_local(void *ctx, bool on) {
	(void)ctx;
	__atomic_store_n(&sink_off, on, __ATOMIC_SEQ_CST);
}

static int ringing, started_ringing;
static void sink_ringing(void *ctx, bool on) {
	(void)ctx;
	__atomic_store_n(&ringing, on, __ATOMIC_SEQ_CST);
}

static atomic_uint heard_volume, volume_calls, heard_track, heard_state;

static void volume_heard(unsigned int level) {
	atomic_store(&heard_volume, level);
	atomic_fetch_add(&volume_calls, 1);
}

static void state_heard(uint32_t track, uint8_t state) {
	atomic_store(&heard_track, track);
	atomic_store(&heard_state, state);
}

static bool sink_returns(bool started) {
	return !started && __atomic_load_n(&sink_back, __ATOMIC_SEQ_CST);
}

static int sink_start(void *ctx, unsigned rate, unsigned output, unsigned step) {
	__atomic_store_n(&started_ringing, __atomic_load_n(&ringing, __ATOMIC_SEQ_CST), __ATOMIC_SEQ_CST);
	__atomic_store_n(&sink_playing, sink_preferred() != 0, __ATOMIC_SEQ_CST);
	return fakeout_ops.start(ctx, rate, output, step);
}

static struct player_out_ops service_ops;

static void start_service(struct fakeout *fo, const char *dir) {
	struct audiod_config cfg = {0};

	cfg.settings_dir = dir;
	service_ops = fakeout_ops;
	service_ops.start = sink_start;
	service_ops.preferred_rate = sink_preferred;
	service_ops.local = sink_local;
	service_ops.ringing = sink_ringing;
	service_ops.voice = voice_route;
	service_ops.capture_start = mic_start;
	service_ops.capture_read = mic_read;
	service_ops.capture_stop = mic_stop;
	service_ops.tone = tone_out;
	service_ops.tone_active = tone_active;
	service_ops.stock_tone = stock_tone;
	cfg.call_active = active_call;
	cfg.call_live = live_call;
	cfg.call_volume = 4;
	cfg.out = &service_ops;
	cfg.out_ctx = fo;
	cfg.sink_returns = sink_returns;
	cfg.volume = volume_heard;
	cfg.state = state_heard;
	steps(cfg.step_db10[0]);
	steps(cfg.step_db10[1]);
	cfg.accessory = accessory;
	cfg.accessory_poll_ms = 50;
	cfg.headset = headset;
	unsigned int calls = atomic_load(&volume_calls);
	CHECK_INT(audiod_start(&cfg), 0);
	CHECK(atomic_load(&volume_calls) == calls + 1);
}

/* In a connected call at the start and at the end. */
static void test_call_routes(struct bus *ui) {
	const uint8_t both = AUDIOD_FLAG_CALL_SPEAKER | AUDIOD_FLAG_CALL_MUTED;
	struct audiod_status st;

	set_accessory(AUDIOD_OUT_SPEAKER);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_EARPIECE, false));
	CHECK_INT(call_switch(ui, 1, -1, &st), 0);
	CHECK((st.flags & both) == AUDIOD_FLAG_CALL_SPEAKER);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, false));
	CHECK_INT(call_switch(ui, -1, 1, &st), 0);
	CHECK((st.flags & both) == both);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, true));
	/* A headset takes the call from the loudspeaker; the microphone stays off. */
	set_accessory(AUDIOD_OUT_HEADSET);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_HEADSET, true));
	CHECK((status(ui).flags & both) == AUDIOD_FLAG_CALL_MUTED);
	CHECK_INT(call_switch(ui, 1, 0, &st), 0);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, false));
	CHECK_INT(call_switch(ui, 0, -1, &st), 0);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_HEADSET, false));
	set_accessory(AUDIOD_OUT_SPEAKER);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_EARPIECE, false));
	/* On hold they are kept, after the call they are not. */
	CHECK_INT(call_switch(ui, 1, 1, &st), 0);
	__atomic_store_n(&dialling, true, __ATOMIC_SEQ_CST);
	connect_call(ui, false);
	WAIT_UNTIL(!voice_running());
	CHECK((status(ui).flags & both) == both);
	connect_call(ui, true);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, true));
	__atomic_store_n(&dialling, false, __ATOMIC_SEQ_CST);
	connect_call(ui, false);
	WAIT_UNTIL(!voice_running());
	WAIT_UNTIL(!(status(ui).flags & both));
	CHECK_INT(call_switch(ui, 1, 1, &st), -ENOTCONN);
	/* Chosen while it was dialled. */
	__atomic_store_n(&dialling, true, __ATOMIC_SEQ_CST);
	CHECK_INT(call_switch(ui, 1, -1, &st), 0);
	connect_call(ui, true);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, false));
	__atomic_store_n(&dialling, false, __ATOMIC_SEQ_CST);
	CHECK_INT(call_switch(ui, 0, -1, &st), 0);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_EARPIECE, false));
}

/* A call's route that fails to open gets one more try. In a connected call at the start and at the end. */
static void test_call_route_fails(struct bus *ui) {
	unsigned int n = voice_starts;

	__atomic_store_n(&voice_fails, 1, __ATOMIC_SEQ_CST);
	CHECK_INT(call_switch(ui, 1, -1, NULL), 0);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_SPEAKER, false));
	CHECK(voice_starts == n + 2);
	/* Only one, until something about the call changes. */
	__atomic_store_n(&voice_fails, 3, __ATOMIC_SEQ_CST);
	CHECK_INT(call_switch(ui, 0, -1, NULL), 0);
	WAIT_UNTIL(__atomic_load_n(&voice_starts, __ATOMIC_SEQ_CST) == n + 4);
	sleep_ms(700);
	CHECK(voice_starts == n + 4 && !voice_running());
	CHECK_INT(call_volume(ui, 3, 0), 0);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_EARPIECE, false));
	CHECK(voice_starts == n + 6);
	/* An SGOLD phone has four levels. */
	CHECK_INT(status(ui).call_levels, AUDIOD_CALL_VOLUME_MAX);
	__atomic_store_n(&service_ops.call_levels, 4, __ATOMIC_SEQ_CST);
	CHECK_INT(call_volume(ui, 5, 0), -ERANGE);
	CHECK_INT(call_volume(ui, -1, 3), 0);
	CHECK_INT(status(ui).call_volume, 4);
	CHECK_INT(status(ui).call_levels, 4);
	/* Status reports the requested level before the player thread applies it. */
	WAIT_UNTIL(__atomic_load_n(&voice_level, __ATOMIC_SEQ_CST) == 4);
	CHECK(voice_is(AUDIOD_OUT_EARPIECE, false));
	__atomic_store_n(&service_ops.call_levels, 0, __ATOMIC_SEQ_CST);
	CHECK_INT(call_volume(ui, 3, 0), 0);
	WAIT_UNTIL(__atomic_load_n(&voice_level, __ATOMIC_SEQ_CST) == 3);
	n = __atomic_load_n(&voice_starts, __ATOMIC_SEQ_CST);
	/* A call that ends meanwhile isn't opened again. */
	__atomic_store_n(&voice_fails, 1, __ATOMIC_SEQ_CST);
	CHECK_INT(call_volume(ui, 2, 0), 0);
	WAIT_UNTIL(__atomic_load_n(&voice_starts, __ATOMIC_SEQ_CST) == n + 1 && !voice_running());
	__atomic_store_n(&routed, true, __ATOMIC_SEQ_CST); /* the stand-in checks that a call is there to end */
	connect_call(ui, false);
	sleep_ms(700);
	CHECK(voice_starts == n + 1 && !voice_running());
	connect_call(ui, true);
	WAIT_UNTIL(voice_is(AUDIOD_OUT_EARPIECE, false));
}

static void call_state(struct bus *tel, uint8_t state, uint8_t cause) {
	const struct telephony_call c = {.state = state, .cause = cause};

	__atomic_store_n(&dialling, state != TELEPHONY_CALL_NONE && state != TELEPHONY_CALL_ENDED,
	        __ATOMIC_SEQ_CST);
	CHECK(bus_publish(tel, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_CALL, &c, sizeof(c)) > 0);
}

static bool tone_is(enum call_tone tone, unsigned int n) {
	return __atomic_load_n(&tones, __ATOMIC_SEQ_CST) == n &&
	       __atomic_load_n(&tone_state, __ATOMIC_SEQ_CST) == 1 &&
	       tone_heard.words == call_tone_def(tone)->words;
}

static bool tone_silent(void) {
	return !__atomic_load_n(&tone_state, __ATOMIC_SEQ_CST);
}

/* In a connected call at the start and at the end; nothing plays. */
static void test_call_tones(struct bus *ui) {
	struct bus *tel = bus_open(BUS_EP_TEST1, 0);
	struct audiod_status st;
	unsigned int n = tones;

	CHECK(tel != NULL);
	call_state(tel, TELEPHONY_CALL_ACTIVE, 0);
	/* A second caller, into the call's own route; the tone moves with the call. */
	call_state(tel, TELEPHONY_CALL_WAITING, 0);
	WAIT_UNTIL(tone_is(CALL_TONE_WAITING, n + 1));
	CHECK(tone_heard.output == AUDIOD_OUT_EARPIECE && tone_heard.target == SRT_TARGET_DSP);
	CHECK(tone_heard.step == status(ui).call_volume);
	CHECK_INT(call_switch(ui, 1, -1, &st), 0);
	WAIT_UNTIL(tone_is(CALL_TONE_WAITING, n + 2) && voice_is(AUDIOD_OUT_SPEAKER, false));
	CHECK_INT(call_switch(ui, 0, -1, &st), 0);
	WAIT_UNTIL(tone_is(CALL_TONE_WAITING, n + 3) && voice_is(AUDIOD_OUT_EARPIECE, false));
	call_state(tel, TELEPHONY_CALL_ACTIVE, 0);
	WAIT_UNTIL(tone_silent());
	/* An alarm in the call: once, where the call is, as loud as a second caller's tone. */
	const struct audiod_msg alarm = {.u.value = AUDIOD_BEEP_CALL_ALARM};
	CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &alarm, sizeof(alarm.u.value), NULL), 0);
	n++;
	WAIT_UNTIL(tone_is(CALL_TONE_ALARM, n + 3));
	CHECK(tone_heard.output == AUDIOD_OUT_EARPIECE && tone_heard.target == SRT_TARGET_DSP &&
	        tone_heard.step == status(ui).call_volume && tone_heard.call && !tone_heard.endless);
	__atomic_store_n(&tone_state, 2, __ATOMIC_SEQ_CST);
	WAIT_UNTIL(tone_silent());
	/* Not in place of the second caller's, and not while the other phone only rings or the call waits. */
	static const uint8_t others[] = {TELEPHONY_CALL_WAITING, TELEPHONY_CALL_ALERTING, TELEPHONY_CALL_HELD};
	for (unsigned int i = 0; i < 3; i++) {
		call_state(tel, others[i], 0);
		if (i < 2)
			n++;
		if (i == 2)
			connect_call(ui, false);
		else
			WAIT_UNTIL(tone_is(i ? CALL_TONE_RINGING : CALL_TONE_WAITING, n + 3));
		CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &alarm, sizeof(alarm.u.value), NULL), -EBUSY);
	}
	sleep_ms(50);
	CHECK(tones == n + 3 && tone_silent());
	connect_call(ui, true);
	call_state(tel, TELEPHONY_CALL_ACTIVE, 0);
	WAIT_UNTIL(voice_running());
	/* The end's tone: after the call's route has gone, where it was; the same event again and the
	 * call's record going away don't touch it. */
	call_state(tel, TELEPHONY_CALL_ENDED, 41);
	connect_call(ui, false);
	WAIT_UNTIL(tone_is(CALL_TONE_DROPPED, n + 4) && !voice_running());
	CHECK(tone_heard.output == AUDIOD_OUT_EARPIECE);
	call_state(tel, TELEPHONY_CALL_ENDED, 41);
	call_state(tel, TELEPHONY_CALL_NONE, 0);
	sleep_ms(100);
	CHECK(tone_is(CALL_TONE_DROPPED, n + 4));
	__atomic_store_n(&tone_state, 2, __ATOMIC_SEQ_CST); /* it has played */
	WAIT_UNTIL(tone_silent());
	/* A call on the loudspeaker that fails sounds there, at the stock's level for it. */
	call_state(tel, TELEPHONY_CALL_DIALING, 0);
	CHECK_INT(call_switch(ui, 1, -1, &st), 0);
	call_state(tel, TELEPHONY_CALL_ENDED, 17);
	WAIT_UNTIL(tone_is(CALL_TONE_BUSY, n + 5));
	CHECK(tone_heard.output == AUDIOD_OUT_SPEAKER && tone_heard.step == 2);
	/* The next call ends it. */
	call_state(tel, TELEPHONY_CALL_DIALING, 0);
	WAIT_UNTIL(tone_silent());
	call_state(tel, TELEPHONY_CALL_ALERTING, 0);
	WAIT_UNTIL(tone_is(CALL_TONE_RINGING, n + 6));
	call_state(tel, TELEPHONY_CALL_ACTIVE, 0);
	connect_call(ui, true);
	WAIT_UNTIL(tone_silent() && voice_running());
	/* The user hangs up: nothing. */
	call_state(tel, TELEPHONY_CALL_ENDED, 0);
	sleep_ms(100);
	CHECK(tones == n + 6 && tone_silent());
	bus_close(tel);
}

static void test_call_tone_causes(void) {
	const struct telephony_call dialled = {.state = TELEPHONY_CALL_DIALING};
	struct telephony_call rings = {.state = TELEPHONY_CALL_ALERTING};
	static const uint8_t none[] = {0, 16, 22, 30, 31}, congestion[] = {34, 42, 44, 49, 58};

	for (unsigned int from = TELEPHONY_CALL_NONE; from <= TELEPHONY_CALL_WAITING_HELD; from++)
		for (unsigned int cause = 0; cause < 128; cause++) {
			const struct telephony_call c = {
			        .state = TELEPHONY_CALL_ENDED, .cause = (uint8_t)cause};
			const bool talked = from >= TELEPHONY_CALL_ACTIVE;
			enum call_tone want = CALL_TONE_FAILED;

			if (memchr(none, (int)cause, sizeof(none)) || from == TELEPHONY_CALL_NONE ||
			        from == TELEPHONY_CALL_INCOMING || from == TELEPHONY_CALL_ENDED)
				want = CALL_TONE_NONE;
			else if (cause == 17)
				want = CALL_TONE_BUSY;
			else if (cause == 41 || (cause == 47 && talked))
				want = talked ? CALL_TONE_DROPPED : CALL_TONE_CONGESTION;
			else if (memchr(congestion, (int)cause, sizeof(congestion)))
				want = CALL_TONE_CONGESTION;
			struct telephony_call was = {.state = (uint8_t)from};
			CHECK_INT(call_tone_for(&was, &c), want);
			was.cause = 1; /* the network has said so in the call */
			CHECK_INT(
			        call_tone_for(&was, &c), from == TELEPHONY_CALL_ACTIVE ? CALL_TONE_NONE : want);
		}
	CHECK_INT(call_tone_for(&dialled, &rings), CALL_TONE_RINGING);
	rings.inband = 1; /* the network's own */
	CHECK_INT(call_tone_for(&dialled, &rings), CALL_TONE_NONE);
	/* A second number while the first call is held. */
	struct telephony_call second = {.state = TELEPHONY_CALL_DIALING_HELD}, held = {.state = TELEPHONY_CALL_HELD};
	rings = (struct telephony_call){.state = TELEPHONY_CALL_ALERTING_HELD};
	CHECK_INT(call_tone_for(&held, &second), CALL_TONE_NONE);
	CHECK_INT(call_tone_for(&second, &rings), CALL_TONE_RINGING);
	CHECK_INT(call_tone_for(&second, &held), CALL_TONE_NONE);
	held.cause = 17;
	CHECK_INT(call_tone_for(&rings, &held), CALL_TONE_BUSY);
	second.state = TELEPHONY_CALL_ACTIVE;
	CHECK_INT(call_tone_for(&second, &held), CALL_TONE_NONE);
	rings.inband = 1;
	CHECK_INT(call_tone_for(&second, &rings), CALL_TONE_NONE);
	for (enum call_tone t = CALL_TONE_NONE + 1; t < CALL_TONES; t++) {
		const struct call_tone_def *d = call_tone_def(t);
		struct srt_reader r;
		struct srt_event ev;
		unsigned int notes = 0, ms = 0;
		int got;

		srt_reader_init(&r, (const uint8_t *)d->words, d->n);
		while (notes < 100 && (got = srt_next(&r, &ev)) == 1 && ev.type == SRT_EV_NOTE) {
			notes++;
			ms += ev.duration;
		}
		CHECK(d->endless ? notes == 100
		                 : got == 1 && ev.type == SRT_EV_END && (t == CALL_TONE_ALARM ? ms == 210 : ms >= 1200 && ms <= 6000));
		CHECK(d->level >= 1 && d->level <= AUDIOD_CALL_VOLUME_MAX);
	}
}

static void test_service(void) {
	struct fakeout fo;
	struct bus *ui;
	struct audiod_msg m;
	struct audiod_status st;
	char dir[512], longname[400], longpath[512];

	snprintf(dir, sizeof(dir), "%s/settings", work);
	mkdir(dir, 0755);
	unlink(wpath("settings/audio"));
	memset(longname, 'x', 150);
	snprintf(longname + 150, sizeof(longname) - 150, ".wav");
	snprintf(longpath, sizeof(longpath), "%s/%s", work, longname);
	make_wav(longname, 2.0, 48000, 2);

	fakeout_init(&fo, 640, true);
	set_accessory(AUDIOD_OUT_HEADSET);
	start_service(&fo, dir);
	ui = bus_open(BUS_EP_UI, 0);
	CHECK(ui != NULL);
	CHECK_INT(bus_subscribe(ui, BUS_TOPIC_PLAYBACK), 0);
	st = status(ui);
	CHECK(st.state == AUDIOD_STOPPED && st.output == AUDIOD_OUT_HEADSET);
	CHECK(st.volume == AUDIOD_VOLUME_MAX * 6 / 10 && st.eq == AUDIOD_EQ_FLAT);

	/* A partial path belongs to its sender. Reopening the same endpoint does
	 * not grant it a previous client's unfinished transfer. */
	struct bus *other = bus_open(BUS_EP_TEST0, 0);
	CHECK(other != NULL);
	m = (struct audiod_msg){.u.part = {.len = 3, .data = "abc"}};
	CHECK_INT(call(other, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL), 0);
	m.u.part.offset = 3;
	CHECK_INT(call(ui, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL), -ECANCELED);
	bus_close(other);
	other = bus_open(BUS_EP_TEST0, 0);
	CHECK(other != NULL);
	CHECK_INT(call(other, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL), -ECANCELED);
	m.u.part.offset = 0;
	CHECK_INT(call(ui, AUDIOD_REQ_PATH, &m, 4, NULL), -EINVAL);
	CHECK_INT(call(ui, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL), 0);
	m.u.part.offset = 4;
	CHECK_INT(call(ui, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL), -EINVAL);
	m = (struct audiod_msg){0};
	CHECK_INT(call(other, AUDIOD_REQ_OPEN, &m, sizeof(m.u.open), NULL), -ECANCELED);
	bus_close(other);

	/* The stock's own tones, by number. */
	struct audiod_open open = {0};
	CHECK_INT(status(ui).stock_tones, 2);
	CHECK_INT(audiod_client_open(ui, AUDIOD_STOCK_TONE "3", 0, 0, 0, CALL_MS), -ENOENT);
	CHECK_INT(audiod_client_open_slot(ui, AUDIOD_STOCK_TONE "1", &open, &st, CALL_MS), 0);
	CHECK(st.format == TAGS_FMT_SRT && st.duration_ms == 996 && st.sample_rate == 44100);

	/* A path longer than one message, in parts. The DAC plays its first 200 ms and waits:
	 * the 2 s track stays the current one, playing, until the seek below. */
	open.play = 1;
	struct audiod_status opened = {0};
	fakeout_limit(&fo, 9600);
	CHECK_INT(audiod_client_open_slot(ui, longpath, &open, &opened, CALL_MS), 0);
	CHECK_INT(call(ui, AUDIOD_REQ_OPEN, &m, sizeof(m.u.open), NULL), -ECANCELED);
	WAIT_UNTIL((st = status(ui), st.state == AUDIOD_PLAYING && fo.running));
	CHECK(st.state == AUDIOD_PLAYING && st.sample_rate == 48000 && st.out_rate == 48000);
	CHECK(fo.running && fo.output == AUDIOD_OUT_HEADSET);
	CHECK_INT(audiod_client_open(ui, "/nonexistent/x.mp3", 1, 0, 0, CALL_MS), -ENOENT);

	/* A delayed cancellation for a previous track cannot drop a new successor. */
	CHECK(opened.track && opened.track == st.track);
	open = (struct audiod_open){.slot = 1, .after_track = opened.track + 1};
	CHECK_INT(audiod_client_open_slot(ui, longpath, &open, NULL, CALL_MS), -ECANCELED);
	CHECK(!status(ui).has_next);
	open.after_track = opened.track;
	CHECK_INT(audiod_client_open_slot(ui, longpath, &open, NULL, CALL_MS), 0);
	CHECK(status(ui).has_next);
	m = (struct audiod_msg){.u.value = st.track + 1};
	CHECK_INT(call(ui, AUDIOD_REQ_CANCEL_NEXT, &m, sizeof(m.u.value), NULL), 0);
	CHECK(status(ui).has_next);
	m.u.value = st.track;
	CHECK_INT(call(ui, AUDIOD_REQ_CANCEL_NEXT, &m, sizeof(m.u.value), NULL), 0);
	CHECK(!status(ui).has_next);

	/* Volume: absolute, relative, clamped; stored. */
	memset(&m, 0, sizeof(m));
	m.u.volume.level = 5;
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	m.u.volume.level = -1;
	m.u.volume.delta = -10;
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	CHECK(status(ui).volume == 0);
	m.u.volume.delta = 3;
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	CHECK(status(ui).volume == 3 && atomic_load(&heard_volume) == 3);
	/* Only a headset's own keys are announced: the phone shows its own at once. */
	struct bus_msg heard;
	while (bus_recv(ui, &heard, 50) >= 0)
		CHECK(heard.h.type != AUDIOD_EVT_VOLUME);
	m.u.volume.delta = 2;
	m.u.volume.remote = 1;
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	ssize_t got;
	while ((got = bus_recv(ui, &heard, 1000)) >= 0 && heard.h.type != AUDIOD_EVT_VOLUME)
		;
	CHECK(got >= 0 && ((struct audiod_msg *)heard.data)->u.value == 5);
	m.u.volume.level = 5;
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	while (bus_recv(ui, &heard, 50) >= 0)
		CHECK(heard.h.type != AUDIOD_EVT_VOLUME);

	/* EQ: a custom set, clamped and stored. */
	memset(&m, 0, sizeof(m));
	m.u.eq.preset = AUDIOD_EQ_CUSTOM;
	m.u.eq.gains[0] = 20;
	m.u.eq.gains[4] = -3;
	CHECK_INT(call(ui, AUDIOD_REQ_EQ, &m, sizeof(m.u.eq), NULL), 0);
	CHECK(status(ui).eq == AUDIOD_EQ_CUSTOM);
	m.u.eq.preset = 9;
	CHECK_INT(call(ui, AUDIOD_REQ_EQ, &m, sizeof(m.u.eq), NULL), -EINVAL);

	/* Focus: calls are reserved. Unknown requests: -ENOSYS. */
	memset(&m, 0, sizeof(m));
	m.u.focus.focus = AUDIOD_FOCUS_CALL;
	m.u.focus.acquire = 1;
	CHECK_INT(call(ui, AUDIOD_REQ_FOCUS, &m, sizeof(m.u.focus), NULL), -ENOTSUP);
	m.u.focus.focus = AUDIOD_FOCUS_BEEP;
	CHECK_INT(call(ui, AUDIOD_REQ_FOCUS, &m, sizeof(m.u.focus), NULL), 0);
	CHECK_INT(call(ui, AUDIOD_EVT_STATE, NULL, 0, NULL), -ENOSYS);
	m.u.value = AUDIOD_BEEP_KEY;
	CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value), NULL), 0);
	m.u.value = AUDIOD_TONE(880, 50, 10);
	CHECK_INT(call(ui, AUDIOD_REQ_TONE, &m, sizeof(m.u.value), NULL), 0);
	m.u.value = AUDIOD_TONE(880, 0, 10);
	CHECK_INT(call(ui, AUDIOD_REQ_TONE, &m, sizeof(m.u.value), NULL), -EINVAL);

	/* A request shorter than its payload is refused, not read from the last message's bytes. */
	static const uint16_t sized[] = {AUDIOD_REQ_PATH, AUDIOD_REQ_OPEN, AUDIOD_REQ_SEEK,
	        AUDIOD_REQ_VOLUME, AUDIOD_REQ_EQ, AUDIOD_REQ_BEEP, AUDIOD_REQ_FOCUS,
	        AUDIOD_REQ_OPTIONS, AUDIOD_REQ_TONE, AUDIOD_REQ_MIDI, AUDIOD_REQ_MIDI_LEVEL,
	        AUDIOD_REQ_FEED, AUDIOD_REQ_CANCEL_NEXT, AUDIOD_REQ_SRT, AUDIOD_REQ_CAPTURE,
	        AUDIOD_REQ_RING};
	for (size_t i = 0; i < sizeof(sized) / sizeof(sized[0]); i++)
		CHECK_INT(call(ui, sized[i], NULL, 0, NULL), -EINVAL);
	memset(&m, 0, sizeof(m));
	CHECK_INT(call(ui, AUDIOD_REQ_MIDI, &m, sizeof(m.u.midi) - 1, NULL), -EINVAL);
	CHECK_INT(call(ui, AUDIOD_REQ_FEED, &m, offsetof(struct audiod_msg, u.feed.play), NULL),
	        -EINVAL);
	/* An expired FEED on the bus cannot refer to the former writer. */
	struct bus_msg late;
	m.u.feed.feed = UINT64_MAX;
	CHECK(bus_call(ui, BUS_EP_AUDIOD, AUDIOD_REQ_FEED, &m, sizeof(m.u.feed), &late, 5000) >= 0);
	CHECK_INT(late.h.status, -ECANCELED);

	/* The headset's button changes its code; it plays on. */
	set_headset(AUDIOD_HEADSET_PRESSED);
	set_accessory(AUDIOD_OUT_SPEAKER);
	CHECK_INT(button(ui, 1000), -1); /* low since the headset came: no button */
	st = status(ui);
	CHECK(st.state == AUDIOD_PLAYING && st.output == AUDIOD_OUT_HEADSET);
	set_headset(AUDIOD_HEADSET_IN);
	sleep_ms(200);
	set_headset(AUDIOD_HEADSET_PRESSED);
	sleep_ms(200);
	set_headset(AUDIOD_HEADSET_IN);
	CHECK_INT(button(ui, WAIT_MS), AUDIOD_BUTTON_SHORT);
	set_headset(AUDIOD_HEADSET_PRESSED);
	CHECK_INT(button(ui, WAIT_MS), AUDIOD_BUTTON_HOLD);
	set_headset(AUDIOD_HEADSET_IN);
	CHECK_INT(button(ui, 300), -1);

	/* Unplugging the headset pauses (the default) and moves to the loudspeaker. */
	set_headset(AUDIOD_HEADSET_GONE);
	WAIT_UNTIL((st = status(ui), st.state == AUDIOD_PAUSED && st.output == AUDIOD_OUT_SPEAKER));
	CHECK(st.state == AUDIOD_PAUSED && st.output == AUDIOD_OUT_SPEAKER);
	uint32_t paused_at = st.position_ms;

	/* With the option off, plugging and unplugging only moves the output. */
	memset(&m, 0, sizeof(m));
	m.u.options.pause_on_unplug = 0;
	CHECK_INT(call(ui, AUDIOD_REQ_OPTIONS, &m, sizeof(m.u.options), NULL), 0);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	set_accessory(AUDIOD_OUT_HEADSET);
	WAIT_UNTIL((st = status(ui), st.output == AUDIOD_OUT_HEADSET));
	CHECK(st.state == AUDIOD_PLAYING && st.output == AUDIOD_OUT_HEADSET);
	set_accessory(AUDIOD_OUT_SPEAKER);
	WAIT_UNTIL((st = status(ui), st.output == AUDIOD_OUT_SPEAKER));
	/* The output thread, waiting for the DAC, restarts the output on the speaker once the DAC
	 * takes another block. */
	fakeout_grant(&fo, 1920);
	WAIT_UNTIL(
	        (st = status(ui), st.output == AUDIOD_OUT_SPEAKER && fo.output == AUDIOD_OUT_SPEAKER));
	CHECK(st.state == AUDIOD_PLAYING && st.output == AUDIOD_OUT_SPEAKER);
	CHECK(fo.output == AUDIOD_OUT_SPEAKER);

	/* Seek, then the end of the track: STATE events while playing, END at the end. */
	m.u.value = 1500;
	CHECK_INT(call(ui, AUDIOD_REQ_SEEK, &m, sizeof(m.u.value), NULL), 0);
	fakeout_unlimit(&fo);
	bool saw_state = false, saw_end = false;

	for (long until = now_ms() + WAIT_MS; !saw_end && now_ms() < until;) {
		struct bus_msg ev;

		if (bus_recv(ui, &ev, 100) < 0)
			continue;
		if (ev.h.type == AUDIOD_EVT_STATE)
			saw_state = true;
		if (ev.h.type == AUDIOD_EVT_END)
			saw_end = true;
	}
	CHECK(saw_state && saw_end);
	st = status(ui);
	CHECK(st.state == AUDIOD_STOPPED && st.position_ms == 2000);
	CHECK(paused_at > 0);

	/* Settings survive a restart. */
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL), 0);
	bus_close(ui);
	audiod_stop();
	set_accessory(AUDIOD_OUT_SPEAKER);
	start_service(&fo, dir);
	ui = bus_open(BUS_EP_UI, 0);
	st = status(ui);
	CHECK(st.volume == 5 && st.eq == AUDIOD_EQ_CUSTOM && st.output == AUDIOD_OUT_SPEAKER);
	/* Releasing an idle call must not start a zero-rate PCM stream.
	 * Wait for a second route to bracket the output thread's idle pass. */
	unsigned idle_starts = fo.starts;
	connect_call(ui, true);
	WAIT_UNTIL(voice_running());
	connect_call(ui, false);
	WAIT_UNTIL(!voice_running());
	connect_call(ui, true);
	WAIT_UNTIL(voice_running());
	CHECK(fo.starts == idle_starts);
	connect_call(ui, false);
	WAIT_UNTIL(!voice_running());
	/* A connected call preempts PCM and keeps media out until release. The DAC holds the
	 * track's first block until the call connects, so the track can't end unseen. */
	fakeout_limit(&fo, 0);
	CHECK_INT(audiod_client_open(ui, longpath, 1, 0, 0, CALL_MS), 0);
	WAIT_UNTIL(fo.running);
	CHECK(fo.running);
	fakeout_unlimit(&fo);
	connect_call(ui, true);
	WAIT_UNTIL(voice_running());
	CHECK(status(ui).state == AUDIOD_STOPPED);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), -EBUSY);
	CHECK_INT(audiod_client_open(ui, longpath, 1, 0, 0, CALL_MS), -EBUSY);
	CHECK(status(ui).flags & AUDIOD_FLAG_BUSY);
	fakeout_limit(&fo, 0);
	connect_call(ui, false);
	WAIT_UNTIL(!(status(ui).flags & AUDIOD_FLAG_BUSY));
	CHECK_INT(audiod_client_open(ui, longpath, 1, 0, 0, CALL_MS), 0);
	WAIT_UNTIL(!voice_running() && fo.running);
	CHECK(!voice_running() && fo.running);
	fakeout_unlimit(&fo);
	connect_call(ui, true);
	WAIT_UNTIL(voice_running());
	CHECK(voice_running());
	/* The call's own level: the phone's default, stepped within 1-5, apart from the music's. */
	unsigned int music = status(ui).volume;
	CHECK(voice_level == 4 && status(ui).call_volume == 4);
	CHECK_INT(call_volume(ui, -1, 1), 0);
	WAIT_UNTIL(__atomic_load_n(&voice_level, __ATOMIC_SEQ_CST) == 5);
	CHECK_INT(call_volume(ui, -1, 1), 0);
	CHECK(status(ui).call_volume == 5);
	CHECK_INT(call_volume(ui, 2, 0), 0);
	WAIT_UNTIL(__atomic_load_n(&voice_level, __ATOMIC_SEQ_CST) == 2);
	CHECK_INT(call_volume(ui, 6, 0), -ERANGE);
	CHECK_INT(call_volume(ui, 0, 0), 0);
	CHECK(status(ui).call_volume == 4);
	CHECK_INT(call_volume(ui, 2, 0), 0);
	CHECK(voice_running() && status(ui).volume == music);
	test_call_routes(ui);
	test_call_route_fails(ui);
	test_call_tones(ui);
	bus_close(ui);
	audiod_stop();
	CHECK(!voice_running());
	__atomic_store_n(&connected, false, __ATOMIC_SEQ_CST);
	start_service(&fo, dir);
	ui = bus_open(BUS_EP_UI, 0);
	CHECK(status(ui).call_volume == 2 && status(ui).volume == music);
	bus_close(ui);
	audiod_stop();
	fakeout_free(&fo);

	static const struct settings_key keys[] = {
	        SETTINGS_KEY_BLOB(3, "eq_custom", NULL, 0, AUDIOD_EQ_BANDS),
	};
	static const struct settings_ns ns = {"audio", SETTINGS_NS_AUDIO, 1, keys, 1, NULL};
	struct settings *s = settings_open(&ns, dir, NULL);
	int8_t g[AUDIOD_EQ_BANDS];

	CHECK(s != NULL);
	if (s) {
		CHECK(settings_get_blob(s, 3, g, sizeof(g)) == AUDIOD_EQ_BANDS);
		CHECK(g[0] == AUDIOD_EQ_DB_MAX && g[4] == -3);
		settings_close(s);
	}
}

static void ring_off(struct bus *b, unsigned int flags) {
	struct audiod_msg m = {.u.ring.flags = (uint8_t)flags};

	CHECK_INT(call(b, AUDIOD_REQ_RING, &m, sizeof(m.u.ring), NULL), 0);
}

static int saved_why;

static void *save_recording(void *arg) {
	int16_t pcm[AUDIOD_CAPTURE_BLOCK_MAX];
	uint64_t t;
	long n;

	while ((n = audiod_capture_read(arg, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS)) >= 0)
		;
	nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
	/* audiod is busy with the switch-off: a CAPTURE_STOP now would wait for it, and it for us. */
	CHECK(audiod_capture_shutdown(arg));
	__atomic_store_n(&saved_why, (int)n, __ATOMIC_SEQ_CST);
	audiod_capture_unref(arg);
	return NULL;
}

static int stop_capture(struct bus *b, struct audiod_capture *c, int timeout_ms) {
	struct audiod_msg m = {.u.capture.capture = (uintptr_t)c};
	return audiod_client_call(
	        b, AUDIOD_REQ_CAPTURE_STOP, &m, sizeof(m.u.capture), NULL, timeout_ms);
}

/* A client whose CAPTURE request times out frees its capture: the late request must not reach it,
 * and the microphone must be off. */
static void test_capture_timeout(void) {
	struct fakeout fo;
	char dir[512];

	snprintf(dir, sizeof(dir), "%s/settings", work);
	fakeout_init(&fo, 640, true);
	start_service(&fo, dir);
	struct bus *ui = bus_open(BUS_EP_UI, 0);
	CHECK(ui != NULL);
	int16_t pcm[AUDIOD_CAPTURE_BLOCK_MAX];
	uint64_t t;

	struct audiod_capture *c = audiod_capture_create(8000, 4);
	struct audiod_msg m = {.u.capture.capture = (uintptr_t)c};
	mic_starts = 0;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	CHECK(audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS) > 0);
	/* Once the stop is answered a call rings: the microphone is off. */
	mic_stop_ms = 50;
	CHECK_INT(stop_capture(ui, c, CALL_MS), 0);
	CHECK(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 4, -1, 0, WAIT_MS), 0);
	ring_off(ui, 0);
	mic_stop_ms = 0;
	CHECK(mic_starts == 1);
	audiod_capture_unref(c);

	/* A silent microphone plus decoded media must deliver non-silent PCM. */
	make_wav("screen.wav", 3.0, 48000, 2);
	CHECK_INT(audiod_monitor_start(true), 0);
	c = audiod_capture_create(8000, 8);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	CHECK_INT(audiod_client_open(ui, wpath("screen.wav"), 0, 0, 1, CALL_MS), 0);
	bool heard = false;
	for (unsigned i = 0; i < 100 && !heard; i++) {
		long count = audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS);
		CHECK(count > 0);
		for (long j = 0; j < count; j++)
			heard |= pcm[j] != 0;
	}
	CHECK(heard);
	/* The synth isn't in the mix: a MIDI file gets in neither from the start nor after other sound. */
	struct audiod_status was = status(ui);
	CHECK(was.state == AUDIOD_PLAYING && (was.flags & (AUDIOD_FLAG_NO_MIDI | AUDIOD_FLAG_BUSY)) == AUDIOD_FLAG_NO_MIDI);
	CHECK_INT(audiod_client_open(ui, wpath("two.mid"), 0, 0, 1, CALL_MS), -EBUSY);
	CHECK(status(ui).state == AUDIOD_PLAYING && status(ui).track == was.track);
	CHECK_INT(stop_capture(ui, c, CALL_MS), 0);
	audiod_capture_unref(c);
	CHECK_INT(audiod_client_open(ui, wpath("two.mid"), 0, 0, 0, CALL_MS), 0);
	was = status(ui);
	CHECK(was.state == AUDIOD_PAUSED && was.format == TAGS_FMT_MIDI && !(was.flags & AUDIOD_FLAG_NO_MIDI));
	c = audiod_capture_create(8000, 8);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	CHECK(status(ui).state == AUDIOD_STOPPED && !status(ui).track);
	CHECK(audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS) > 0);
	CHECK_INT(stop_capture(ui, c, CALL_MS), 0);
	audiod_monitor_stop();
	audiod_capture_unref(c);
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL), 0);

	/* An ordinary STOP leaves a recording alone; the switch-off's ends it and waits for the save. */
	c = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL), 0);
	CHECK(!audiod_capture_ended(c));
	pthread_t saver;
	saved_why = 0;
	pthread_create(&saver, NULL, save_recording, c);
	m = (struct audiod_msg){.u.value = AUDIOD_STOP_ALL};
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, &m, sizeof(m), NULL), 0);
	CHECK_INT(__atomic_load_n(&saved_why, __ATOMIC_SEQ_CST), -ESHUTDOWN);
	CHECK(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	pthread_join(saver, NULL);

	/* A reader that never lets go doesn't hold up the switch-off for long. */
	c = audiod_capture_create(8000, 4);
	audiod_capture_ref(c);
	m = (struct audiod_msg){.u.capture.capture = (uintptr_t)c};
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	struct timespec before, after;
	clock_gettime(CLOCK_MONOTONIC, &before);
	m = (struct audiod_msg){.u.value = AUDIOD_STOP_ALL};
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, &m, sizeof(m), NULL), 0);
	clock_gettime(CLOCK_MONOTONIC, &after);
	CHECK(after.tv_sec - before.tv_sec <= 3);
	audiod_capture_unref(c);
	audiod_capture_unref(c);
	mic_starts = 1;

	/* A headset plugged in and pulled moves the capture to its microphone and back. */
	c = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	WAIT_UNTIL(mic_on_output(AUDIOD_OUT_SPEAKER));
	set_accessory(AUDIOD_OUT_HEADSET);
	WAIT_UNTIL(mic_on_output(AUDIOD_OUT_HEADSET));
	CHECK(mic_on_output(AUDIOD_OUT_HEADSET) && !audiod_capture_ended(c));
	CHECK(audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS) > 0);
	set_accessory(AUDIOD_OUT_SPEAKER);
	WAIT_UNTIL(mic_on_output(AUDIOD_OUT_SPEAKER));
	CHECK(mic_on_output(AUDIOD_OUT_SPEAKER) && !audiod_capture_ended(c));
	CHECK_INT(stop_capture(ui, c, CALL_MS), 0);
	audiod_capture_unref(c);

	/* Neither a tone nor music gets in; a call that connects ends it, and only then has the path. */
	c = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	struct audiod_msg beep = {.u.value = 5};
	CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &beep, sizeof(beep.u.value), NULL), -EBUSY);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), -EBUSY);
	CHECK(status(ui).flags & AUDIOD_FLAG_BUSY);
	WAIT_UNTIL(__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	CHECK(__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST) && !audiod_capture_ended(c));
	mic_stop_ms = 50;
	__atomic_store_n(&dialling, true, __ATOMIC_SEQ_CST);
	connect_call(ui, true);
	WAIT_UNTIL(voice_running());
	mic_stop_ms = 0;
	CHECK(audiod_capture_ended(c));
	long n;
	while ((n = audiod_capture_read(c, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS)) > 0)
		;
	CHECK_INT((int)n, -EINTR);
	__atomic_store_n(&dialling, false, __ATOMIC_SEQ_CST);
	connect_call(ui, false);
	WAIT_UNTIL(!voice_running());

	/* Closing the capture interrupted by the call cannot stop a newer one. */
	struct audiod_capture *replacement = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)replacement;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	CHECK(audiod_capture_read(replacement, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS) > 0);
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE_STOP, NULL, 0, NULL), -EINVAL);
	CHECK_INT(stop_capture(ui, c, CALL_MS), 0);
	audiod_capture_unref(c);
	CHECK(!audiod_capture_ended(replacement));
	CHECK(audiod_capture_read(replacement, pcm, AUDIOD_CAPTURE_BLOCK_MAX, &t, WAIT_MS) > 0);

	/* A stop whose call timed out still ends its own ring. The late request cannot claim it. */
	__atomic_store_n(&hold_service, true, __ATOMIC_SEQ_CST);
	CHECK(stop_capture(ui, replacement, 50) < 0);
	WAIT_UNTIL(__atomic_load_n(&service_held, __ATOMIC_SEQ_CST));
	CHECK(audiod_capture_ended(replacement));
	audiod_capture_unref(replacement);
	__atomic_store_n(&hold_service, false, __ATOMIC_SEQ_CST);
	status(ui);
	WAIT_UNTIL(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	CHECK(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	mic_starts = 1;

	c = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)c;
	__atomic_store_n(&hold_service, true, __ATOMIC_SEQ_CST);
	CHECK(audiod_client_call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL, 50) < 0);
	WAIT_UNTIL(__atomic_load_n(&service_held, __ATOMIC_SEQ_CST));
	CHECK(audiod_capture_ended(c));
	audiod_capture_unref(c);
	__atomic_store_n(&hold_service, false, __ATOMIC_SEQ_CST);
	status(ui); /* the late request was handled before this one */
	CHECK(mic_starts == 1 && !__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));

	/* The timeout after audiod took the capture: the client ends it. */
	c = audiod_capture_create(8000, 4);
	m.u.capture.capture = (uintptr_t)c;
	CHECK_INT(call(ui, AUDIOD_REQ_CAPTURE, &m, sizeof(m.u.capture), NULL), 0);
	WAIT_UNTIL(__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	audiod_capture_end(c, -ETIMEDOUT);
	audiod_capture_unref(c);
	WAIT_UNTIL(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	CHECK(!__atomic_load_n(&mic_on, __ATOMIC_SEQ_CST));
	m.u.value = AUDIOD_BEEP_KEY;
	CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &m, sizeof(m.u.value), NULL), 0);
	bus_close(ui);
	audiod_stop();
	fakeout_free(&fo);
}

/* The output's step for what a rising ringtone has reached after ms, a level lasting level_ms. */
static unsigned int rising_step(long ms, long level_ms) {
	int16_t db[AUDIOD_STEPS + 1];
	struct audiod_volume v;
	const long level = 1 + ms / level_ms;

	steps(db);
	audiod_volume_map(db, (unsigned int)(level < 20 ? level : 20), &v);
	return v.step;
}

/* Ringing: playback pauses and goes on where it was, with its successor; its clients see no other
 * track; a file that can't play is the built-in tone; a call ends it for good. */
static void test_ring(void) {
	struct fakeout fo;
	struct audiod_status st, was;
	struct bus_msg ev;
	char dir[512];

	snprintf(dir, sizeof(dir), "%s/settings", work);
	make_wav("ring.wav", 0.3, 16000, 1);
	make_wav("song.wav", 30.0, 48000, 2);
	fakeout_init(&fo, 640, true);
	start_service(&fo, dir);
	struct bus *ui = bus_open(BUS_EP_UI, 0);
	CHECK(ui != NULL);

	/* Nothing playing: the tone, its level apart from the media volume, then silence. */
	was = status(ui);
	CHECK_INT(audiod_client_ring(ui, NULL, AUDIOD_RING_PING, 20, 1, 0, CALL_MS), 0);
	WAIT_UNTIL(fo.running);
	CHECK(fo.running && fo.step > 0);
	WAIT_UNTIL(!fo.running);
	CHECK(!fo.running);
	st = status(ui);
	CHECK(st.volume == was.volume && st.state == AUDIOD_STOPPED && st.track == was.track);

	CHECK_INT(audiod_client_ring(ui, NULL, AUDIOD_RINGS, 20, 1, 0, CALL_MS), -EINVAL);
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 0, 1, 0, CALL_MS), -EINVAL);
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 20, 0, 0, CALL_MS), -EINVAL);

	CHECK_INT(audiod_client_open(ui, wpath("song.wav"), 0, 0, 1, CALL_MS), 0);
	CHECK_INT(audiod_client_open(ui, wpath("song.wav"), 1, 0, 0, CALL_MS), 0);
	WAIT_UNTIL(status(ui).position_ms > 200);
	CHECK_INT(bus_subscribe(ui, BUS_TOPIC_PLAYBACK), 0);
	unsigned starts = fo.starts;
	CHECK_INT(audiod_client_ring(ui, wpath("ring.wav"), 0, 10, -1, 0, CALL_MS), 0);
	was = status(ui);
	CHECK(was.state == AUDIOD_PAUSED && was.has_next);
	WAIT_UNTIL(atomic_load(&heard_state) == AUDIOD_PAUSED);
	CHECK(atomic_load(&heard_state) == AUDIOD_PAUSED && atomic_load(&heard_track) == was.track);
	WAIT_UNTIL(fo.starts >= starts + 3); /* it repeats */
	CHECK(fo.starts >= starts + 3);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), -EBUSY);
	st = status(ui);
	CHECK(st.flags & AUDIOD_FLAG_BUSY);
	CHECK(st.state == AUDIOD_PAUSED && st.position_ms == was.position_ms && st.track == was.track);
	/* Silenced, playback waits; the end of the call lets it go on. */
	ring_off(ui, 0);
	CHECK(!fo.running && status(ui).state == AUDIOD_PAUSED);
	ring_off(ui, AUDIOD_RING_RESUME);
	st = status(ui);
	CHECK(st.state == AUDIOD_PLAYING && st.has_next && st.track == was.track);
	WAIT_UNTIL(atomic_load(&heard_state) == AUDIOD_PLAYING);
	CHECK(atomic_load(&heard_state) == AUDIOD_PLAYING);
	CHECK(st.position_ms >= was.position_ms && st.position_ms < was.position_ms + 5000);
	while (bus_recv(ui, &ev, 0) >= 0)
		CHECK(ev.h.type != AUDIOD_EVT_TRACK && ev.h.type != AUDIOD_EVT_END &&
		        ev.h.type != AUDIOD_EVT_ERROR);

	/* A timed-out request cannot interrupt the message tone or lose the playback resume. */
	CHECK_INT(audiod_client_ring(ui, NULL, AUDIOD_RING_PING, 10, 20, 0, CALL_MS), 0);
	CHECK(!(status(ui).flags & AUDIOD_FLAG_BUSY));
	struct audiod_capture *capture = audiod_capture_create(8000, 4);
	struct audiod_msg request = {.u.capture.capture = (uintptr_t)capture};
	__atomic_store_n(&hold_service, true, __ATOMIC_SEQ_CST);
	CHECK(audiod_client_call(ui, AUDIOD_REQ_CAPTURE, &request, sizeof(request.u.capture), NULL, 50) < 0);
	WAIT_UNTIL(__atomic_load_n(&service_held, __ATOMIC_SEQ_CST));
	audiod_capture_unref(capture);
	__atomic_store_n(&hold_service, false, __ATOMIC_SEQ_CST);
	CHECK(status(ui).state == AUDIOD_PAUSED);
	CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &(struct audiod_msg){.u.value = AUDIOD_BEEP_KEY},
	        sizeof(request.u.value), NULL), -EBUSY);
	ring_off(ui, AUDIOD_RING_RESUME);
	CHECK(status(ui).state == AUDIOD_PLAYING);

	/* A file that isn't one, or is gone: the tone. A finite one resumes by itself. */
	CHECK_INT(audiod_client_ring(ui, "/nonexistent.mp3", AUDIOD_RING_PING, 10, 1, 0, CALL_MS), 0);
	CHECK(status(ui).state == AUDIOD_PAUSED);
	WAIT_UNTIL(status(ui).state == AUDIOD_PLAYING);
	CHECK(status(ui).state == AUDIOD_PLAYING);

	/* Paused by the user, it stays so. A finite tone gives way to playback. */
	CHECK_INT(call(ui, AUDIOD_REQ_PAUSE, NULL, 0, NULL), 0);
	const long rise = now_ms();
	starts = fo.starts;
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 20, -1, AUDIOD_RING_RISING, CALL_MS), 0);
	WAIT_UNTIL(fo.starts > starts);
	CHECK(fo.step <= rising_step(now_ms() - rise, 815));
	sleep_ms(6000);
	CHECK(fo.step <= rising_step(now_ms() - rise, 815));
	WAIT_UNTIL(fo.step >= rising_step(5500, 817));
	CHECK(now_ms() - rise < 9000); /* all 20 after 15.5 s */
	ring_off(ui, AUDIOD_RING_RESUME);
	CHECK(status(ui).state == AUDIOD_PAUSED);
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, 2, 0, CALL_MS), 0);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	CHECK(status(ui).state == AUDIOD_PLAYING);

	/* Answered: the call has the output, and nothing comes back after it. */
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, -1, 0, CALL_MS), 0);
	__atomic_store_n(&connected, true, __ATOMIC_SEQ_CST);
	WAIT_UNTIL(voice_running());
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, 1, 0, CALL_MS), -EBUSY);
	ring_off(ui, AUDIOD_RING_RESUME);
	CHECK(status(ui).state == AUDIOD_STOPPED);
	__atomic_store_n(&connected, false, __ATOMIC_SEQ_CST);
	WAIT_UNTIL(!voice_running());

	/* A call loses its radio link: the tone sounds in its place, whole or until the call is back.
	 * A request makes audiod look at the call, as telephony's events do. */
	for (int back = 0; back < 2; back++) {
		struct audiod_msg lost = {.u.value = AUDIOD_BEEP_CALL_LOST | 10 << 8};

		__atomic_store_n(&connected, true, __ATOMIC_SEQ_CST);
		status(ui);
		WAIT_UNTIL(voice_running());
		__atomic_store_n(&connected, false, __ATOMIC_SEQ_CST);
		CHECK_INT(call(ui, AUDIOD_REQ_BEEP, &lost, sizeof(lost.u.value), NULL), 0);
		WAIT_UNTIL(fo.running && !voice_running());
		CHECK(fo.running && !voice_running());
		if (back) {
			__atomic_store_n(&connected, true, __ATOMIC_SEQ_CST);
			status(ui);
			WAIT_UNTIL(voice_running());
			CHECK(voice_running());
			__atomic_store_n(&connected, false, __ATOMIC_SEQ_CST);
		}
		WAIT_UNTIL(!fo.running && !voice_running());
		CHECK(!fo.running && !voice_running());
	}

	/* Stopping audiod while it rings. */
	CHECK_INT(audiod_client_ring(ui, wpath("ring.wav"), 0, 10, -1, 0, CALL_MS), 0);
	bus_close(ui);
	audiod_stop();
	CHECK(!fo.running);
	fakeout_free(&fo);
}

static void set_sink(unsigned rate, bool back) {
	__atomic_store_n(&sink_back, back, __ATOMIC_SEQ_CST);
	__atomic_store_n(&sink, rate, __ATOMIC_SEQ_CST);
}

static bool on_sink(const struct fakeout *fo) {
	return fo->running && __atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST);
}

/* The wireless headset goes while music plays on it: for another codec the user picked, the music
 * waits for it and goes on there; otherwise it pauses and stays so. Never on the loudspeaker. */
static void test_sink_returns(void) {
	struct fakeout fo;
	char dir[512];

	snprintf(dir, sizeof(dir), "%s/settings", work);
	make_wav("song.wav", 30.0, 48000, 2);
	make_wav("other.wav", 30.0, 48000, 2);
	fakeout_init(&fo, 640, true);
	set_accessory(AUDIOD_OUT_SPEAKER);
	set_sink(48000, false);
	start_service(&fo, dir);
	struct bus *ui = bus_open(BUS_EP_UI, 0);
	CHECK(ui != NULL);
	CHECK_INT(audiod_client_open(ui, wpath("song.wav"), 0, 0, 1, CALL_MS), 0);
	WAIT_UNTIL(on_sink(&fo));

	set_sink(0, true);
	WAIT_UNTIL(!fo.running);
	unsigned starts = fo.starts;
	uint32_t was_at = status(ui).position_ms;
	sleep_ms(200);
	CHECK(status(ui).state == AUDIOD_PLAYING && !fo.running);
	set_sink(44100, true);
	WAIT_UNTIL(on_sink(&fo));
	CHECK_INT(fo.starts, starts + 1);
	CHECK_INT(fo.rate, 44100);
	CHECK(status(ui).state == AUDIOD_PLAYING && status(ui).position_ms >= was_at);

	/* Paused and played again meanwhile, and another track. */
	set_sink(0, true);
	WAIT_UNTIL(!fo.running);
	starts = fo.starts;
	CHECK_INT(call(ui, AUDIOD_REQ_PAUSE, NULL, 0, NULL), 0);
	sleep_ms(100);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	sleep_ms(100);
	CHECK_INT(audiod_client_open(ui, wpath("other.wav"), 0, 0, 1, CALL_MS), 0);
	sleep_ms(200);
	CHECK(status(ui).state == AUDIOD_PLAYING && !fo.running && fo.starts == starts);
	set_sink(48000, true);
	WAIT_UNTIL(on_sink(&fo));
	CHECK(status(ui).state == AUDIOD_PLAYING && fo.starts == starts + 1);

	/* Paused by the user, it stays so when the headset is back. */
	set_sink(0, true);
	WAIT_UNTIL(!fo.running);
	CHECK_INT(call(ui, AUDIOD_REQ_PAUSE, NULL, 0, NULL), 0);
	set_sink(48000, true);
	sleep_ms(200);
	CHECK(status(ui).state == AUDIOD_PAUSED && !fo.running);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	WAIT_UNTIL(on_sink(&fo));

	/* It didn't come after all. */
	set_sink(0, true);
	WAIT_UNTIL(!fo.running);
	starts = fo.starts;
	sleep_ms(100);
	CHECK(status(ui).state == AUDIOD_PLAYING);
	set_sink(0, false);
	WAIT_UNTIL(status(ui).state == AUDIOD_PAUSED);
	set_sink(48000, false);
	sleep_ms(200);
	CHECK(status(ui).state == AUDIOD_PAUSED && fo.starts == starts);

	/* Switched off or out of range. */
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	WAIT_UNTIL(on_sink(&fo));
	starts = fo.starts;
	set_sink(0, false);
	WAIT_UNTIL(status(ui).state == AUDIOD_PAUSED);
	set_sink(48000, false);
	sleep_ms(200);
	CHECK(status(ui).state == AUDIOD_PAUSED && fo.starts == starts);

	set_sink(0, false);
	bus_close(ui);
	audiod_stop();
	fakeout_free(&fo);
}

/* An alarm is on the loudspeaker whatever is plugged in or connected, and what it paused goes on
 * only where it was. */
static void test_ring_route(void) {
	struct fakeout fo;
	struct audiod_status st;
	char dir[512];
	const unsigned alarm = AUDIOD_RING_SPEAKER;

	snprintf(dir, sizeof(dir), "%s/settings", work);
	make_wav("song.wav", 30.0, 48000, 2);
	make_wav("nothing.wav", 0, 16000, 1);
	fakeout_init(&fo, 640, true);
	set_accessory(AUDIOD_OUT_HEADSET);
	start_service(&fo, dir);
	struct bus *ui = bus_open(BUS_EP_UI, 0);
	CHECK(ui != NULL);

	/* The headset goes while the alarm rings. */
	CHECK_INT(audiod_client_open(ui, wpath("song.wav"), 0, 0, 1, CALL_MS), 0);
	WAIT_UNTIL(fo.running && fo.output == AUDIOD_OUT_HEADSET);
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, -1, alarm, CALL_MS), 0);
	WAIT_UNTIL(fo.running && fo.output == AUDIOD_OUT_SPEAKER);
	CHECK(status(ui).flags & AUDIOD_FLAG_RINGING);
	set_accessory(AUDIOD_OUT_SPEAKER);
	WAIT_UNTIL(status(ui).output == AUDIOD_OUT_SPEAKER);
	ring_off(ui, AUDIOD_RING_RESUME);
	st = status(ui);
	CHECK(st.state == AUDIOD_PAUSED && !(st.flags & AUDIOD_FLAG_RINGING));

	/* A wireless headset keeps the music, not the alarm. */
	__atomic_store_n(&sink, 48000, __ATOMIC_SEQ_CST);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	WAIT_UNTIL(fo.running && __atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	CHECK(__atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	unsigned starts = fo.starts;
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, -1, alarm, CALL_MS), 0);
	WAIT_UNTIL(fo.starts > starts && fo.running);
	CHECK(fo.running && !__atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	ring_off(ui, AUDIOD_RING_RESUME);
	WAIT_UNTIL(fo.running && __atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	CHECK(status(ui).state == AUDIOD_PLAYING && __atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	/* A call's ringtone is where the music was. */
	starts = fo.starts;
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, -1, 0, CALL_MS), 0);
	WAIT_UNTIL(fo.starts > starts && fo.running);
	CHECK(__atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	CHECK(__atomic_load_n(&started_ringing, __ATOMIC_SEQ_CST));
	starts = fo.starts;
	ring_off(ui, AUDIOD_RING_RESUME);
	WAIT_UNTIL(fo.starts > starts && fo.running);
	CHECK(!__atomic_load_n(&started_ringing, __ATOMIC_SEQ_CST));
	/* It goes while the alarm rings. */
	CHECK_INT(audiod_client_ring(ui, NULL, 0, 10, -1, alarm, CALL_MS), 0);
	__atomic_store_n(&sink, 0, __ATOMIC_SEQ_CST);
	ring_off(ui, AUDIOD_RING_RESUME);
	CHECK(status(ui).state == AUDIOD_PAUSED);

	/* It comes while the music plays on the phone, at the rate that plays: the music moves there. */
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	WAIT_UNTIL(fo.running && !__atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	uint32_t was_at = status(ui).position_ms;
	__atomic_store_n(&sink, 48000, __ATOMIC_SEQ_CST);
	WAIT_UNTIL(fo.running && __atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST));
	st = status(ui);
	CHECK(__atomic_load_n(&sink_playing, __ATOMIC_SEQ_CST) && st.state == AUDIOD_PLAYING);
	CHECK(st.position_ms >= was_at);
	CHECK_INT(call(ui, AUDIOD_REQ_PAUSE, NULL, 0, NULL), 0);
	struct audiod_msg start = {.u.value = 0};
	CHECK_INT(call(ui, AUDIOD_REQ_SEEK, &start, sizeof(start.u.value), NULL), 0);
	WAIT_UNTIL(!fo.running);
	__atomic_store_n(&sink, 0, __ATOMIC_SEQ_CST);

	/* No memory for the ringtone's player: the paused one rings at the alarm's level, and has
	   its own back after it. */
	struct audiod_msg m = {.u.volume.level = 0};
	CHECK_INT(call(ui, AUDIOD_REQ_VOLUME, &m, sizeof(m.u.volume), NULL), 0);
	set_accessory(AUDIOD_OUT_HEADSET);
	CHECK_INT(call(ui, AUDIOD_REQ_PLAY, NULL, 0, NULL), 0);
	WAIT_UNTIL(fo.running && fo.output == AUDIOD_OUT_HEADSET);
	__atomic_store_n(&no_player, true, __ATOMIC_SEQ_CST);
	starts = fo.starts;
	CHECK_INT(audiod_client_ring(ui, wpath("song.wav"), 0, 20, -1, alarm, CALL_MS), 0);
	WAIT_UNTIL(fo.starts > starts && fo.running);
	CHECK(fo.running && fo.output == AUDIOD_OUT_SPEAKER && fo.step > 1);
	ring_off(ui, 0);
	CHECK(!fo.running);
	st = status(ui);
	CHECK(st.state == AUDIOD_PAUSED && !st.volume && st.output == AUDIOD_OUT_HEADSET);
	__atomic_store_n(&no_player, false, __ATOMIC_SEQ_CST);
	ring_off(ui, AUDIOD_RING_RESUME);
	CHECK(status(ui).state == AUDIOD_PLAYING);

	/* A sound file with nothing in it: the tone. */
	size_t before = 0, sound = 0;
	int16_t *pcm;
	CHECK_INT(call(ui, AUDIOD_REQ_STOP, NULL, 0, NULL), 0);
	WAIT_UNTIL(!fo.running);
	before = fakeout_take(&fo, &pcm);
	free(pcm);
	CHECK_INT(audiod_client_ring(ui, wpath("nothing.wav"), 0, 20, -1, alarm, CALL_MS), 0);
	for (int i = 0; i < 100 && sound < 4800; i++) {
		sleep_ms(50);
		size_t n = fakeout_take(&fo, &pcm);
		sound = 0;
		for (size_t j = before; j < n; j++)
			sound += pcm[j] != 0;
		free(pcm);
	}
	CHECK(sound >= 4800);
	bus_close(ui);
	audiod_stop();
	set_accessory(AUDIOD_OUT_SPEAKER);
	fakeout_free(&fo);
}

/* A microphone's offset goes, its sound stays; 16 kHz blocks are 320 samples. */
static void test_capture_offset(void) {
	struct audiod_capture *c = audiod_capture_create(16000, 4);
	int16_t pcm[320], out[AUDIOD_CAPTURE_BLOCK_MAX];
	uint64_t t;
	double sum = 0, sq = 0;
	assert(audiod_capture_block(c) == 320 && !audiod_capture_create(96000, 4));
	for (unsigned b = 0; b < 100; b++) {
		for (unsigned i = 0; i < 320; i++)
			pcm[i] = (int16_t)(-600 + 8000 * sin(2 * PI * 100 * (b * 320 + i) / 16000));
		audiod_capture_put(c, pcm, 320, 20000u * (b + 1));
		assert(audiod_capture_read(c, out, AUDIOD_CAPTURE_BLOCK_MAX, &t, 0) == 320);
		for (unsigned i = 0; b >= 50 && i < 320; i++) {
			sum += out[i];
			sq += (double)out[i] * out[i];
		}
	}
	assert(fabs(sum / 16000) < 2);
	assert(fabs(sqrt(sq / 16000) - 8000 / sqrt(2)) < 60);
	for (unsigned i = 0; i < 320; i++)
		pcm[i] = i & 1 ? INT16_MIN : INT16_MAX; /* no wrap-around */
	audiod_capture_put(c, pcm, 320, 20000u * 101);
	audiod_capture_read(c, out, AUDIOD_CAPTURE_BLOCK_MAX, &t, 0);
	for (unsigned i = 0; i < 320; i++)
		assert(i & 1 ? out[i] < -30000 : out[i] > 30000);
	audiod_capture_unref(c);
}

/* The capture ring's clock: late reads leave no steps, lost blocks do. */
static void test_capture(void) {
	struct audiod_capture *c = audiod_capture_create(8000, 64);
	int16_t pcm[160] = {0}, out[160];
	uint64_t t;
	/* Reads 0-20 ms late (a 10 ms tick), one 35 ms late: every step is 20 ms. */
	static const unsigned late[12] = {3, 12, 19, 5, 35, 0, 14, 8, 20, 2, 11, 6};
	for (unsigned i = 0; i < 12; i++)
		audiod_capture_put(c, pcm, 160, 20000u * (i + 1) + late[i] * 1000u);
	for (unsigned i = 0; i < 12; i++) {
		assert(audiod_capture_read(c, out, 160, &t, 0) == 160);
		assert(t <= 20000u * (i + 1) + late[i] * 1000u && t == 20000u * (i + 1) + 3000u * (i < 5));
	}
	audiod_capture_unref(c);
	/* A block lost before the ring: once the window has passed, the times step by its length. */
	c = audiod_capture_create(8000, 64);
	for (unsigned i = 0; i < 30; i++)
		audiod_capture_put(c, pcm, 160, 20000u * (i + 1 + (i >= 10)) + 4000u);
	uint64_t prev = 0;
	unsigned steps = 0;
	for (unsigned i = 0; i < 30; i++) {
		assert(audiod_capture_read(c, out, 160, &t, 0) == 160);
		if (prev && t - prev != 20000)
			steps++, assert(t - prev == 40000 && i == 17);
		prev = t;
	}
	assert(steps == 1 && t == 31u * 20000u + 4000u);
	audiod_capture_end(c, 0);
	assert(audiod_capture_read(c, out, 160, &t, 0) == -EPIPE);
	audiod_capture_unref(c);
	/* A full ring drops the newest, and the next block is placed after them. */
	c = audiod_capture_create(8000, 2);
	for (unsigned i = 0; i < 4; i++)
		audiod_capture_put(c, pcm, 160, 20000u * (i + 1));
	assert(audiod_capture_dropped(c) == 2);
	assert(audiod_capture_read(c, out, 160, &t, 0) == 160 && t == 20000);
	assert(audiod_capture_read(c, out, 160, &t, 0) == 160 && t == 40000);
	audiod_capture_put(c, pcm, 160, 100000);
	assert(audiod_capture_read(c, out, 160, &t, 0) == 160 && t == 100000);
	audiod_capture_unref(c);
}

static void test_mp4_seek(void) {
	/* One sample per chunk. Looking past entry 15 replaces the first 16 entries. */
	uint8_t data[512] = {0};
	for (unsigned i = 0; i < 32; i++) {
		data[12 * i + 3] = (uint8_t)(i + 1);
		data[12 * i + 7] = 1;
		data[384 + 4 * i + 3] = (uint8_t)(i + 10);
	}
	struct dec_mem_reader mr;
	dec_reader_mem(&mr, data, sizeof(data));
	struct mp4_track t = {.samples = 32, .fixed_size = 1,
	        .stsc = {.n = 32, .esize = 12}, .stco = {.n = 32, .esize = 4, .off = 384}};
	struct mp4_cursor c;
	for (unsigned i = 0; i < 32; i++) {
		CHECK(mp4_seek_sample(&mr.r, &t, &c, i));
		CHECK(c.chunk == i && c.off == i + 10);
	}
	/* Two billion samples of a fixed size in one chunk: their offset takes no walk over them. */
	memset(data, 0, 16);
	data[3] = 1;
	memset(data + 4, 0x7F, 4);
	t = (struct mp4_track){.samples = 0x7F000000, .fixed_size = 300,
	        .stsc = {.n = 1, .esize = 12}, .stco = {.n = 1, .esize = 4, .off = 384}};
	clock_t begin = clock();
	CHECK(mp4_seek_sample(&mr.r, &t, &c, 0x7E000000));
	CHECK(c.off == 10 + 300 * (uint64_t)0x7E000000);
	CHECK(clock() - begin < CLOCKS_PER_SEC / 2);
}

int main(int argc, char **argv) {
	test_mp4_seek();
	char prefix[32];

	if (argc < 2) {
		fprintf(stderr, "usage: %s WORKDIR\n", argv[0]);
		return 2;
	}
	work = argv[1];
	mkdir(work, 0755);
	snprintf(prefix, sizeof(prefix), "/fw89ad%d.", (int)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);

	if (argc > 2 && !strcmp(argv[2], "ring")) {
		test_ring();
		test_ring_route();
		test_sink_returns();
		return check_result("test_audiod ring");
	}
	if (argc > 2 && !strcmp(argv[2], "busy-ui")) {
		test_player_busy_ui();
		test_headset_busy_ui();
		return check_result("test_audiod busy-ui");
	}
	test_capture();
	test_capture_offset();
	test_out_rate();
	test_resampler();
	test_resampler_mono();
	test_resampler_short();
	test_fir();
	test_eq();
	test_volume();
	test_beep();
	test_cache();
	test_cache_runs();
	dec_register_arm();
	test_pcm_feed(1);
	test_pcm_feed(2);
	test_feed_rate();
	test_mono_output_and_sink();
	test_player_basic();
	test_player_gapless();
	test_player_waits();
	test_player_seek_back();
	test_player_events();
	test_player_midi();
	test_midi_wireless();
	test_player_midi_bank();
	test_player_no_synth();
	test_headset_dry();
	test_player_realtime();
	test_call_tone_causes();
	test_service();
	test_capture_timeout();
	return check_result("test_audiod");
}
