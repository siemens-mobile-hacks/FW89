/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/pipeline.h"
#include "speex_resampler.h"

static const unsigned int dsp_rates[] = {32000, 44100, 48000};

/* NuttX's libm has no lrint(). */
static long round_l(double v) {
	return (long)(v >= 0 ? v + 0.5 : v - 0.5);
}

unsigned int audiod_out_rate(unsigned int src) {
	unsigned int best = 0;

	for (unsigned int i = 0; i < 3; i++)
		if (src == dsp_rates[i])
			return src;
	if (src == 0)
		return 44100;
	/* Integer ratios first: the smallest at or above the source, else the largest below. */
	for (unsigned int i = 0; i < 3; i++) {
		unsigned int r = dsp_rates[i];

		if ((r % src == 0 || src % r == 0) && r >= src)
			return r;
	}
	for (unsigned int i = 0; i < 3; i++) {
		unsigned int r = dsp_rates[i];

		if (r % src == 0 || src % r == 0)
			best = r;
	}
	if (best)
		return best;
	for (unsigned int i = 0; i < 3; i++)
		if (dsp_rates[i] > src)
			return dsp_rates[i];
	return 48000;
}

int audiod_resampler_init(struct audiod_resampler *r, unsigned int in_rate, unsigned int channels,
        unsigned int out_rate) {
	int err = 0;

	memset(r, 0, sizeof(*r));
	if (channels < 1 || channels > 2 || in_rate == 0 || out_rate == 0)
		return -EINVAL;
	r->in_rate = in_rate;
	r->out_rate = out_rate;
	r->channels = channels;
	if (in_rate == out_rate)
		return 0;
	r->st = speex_resampler_init(channels, in_rate, out_rate, AUDIOD_RESAMPLE_QUALITY, &err);
	if (!r->st)
		return -ENOMEM;
	speex_resampler_skip_zeros(r->st);
	return 0;
}

void audiod_resampler_set_fir(struct audiod_resampler *r, audiod_fir_fn fn) {
	if (r->st)
		speex_resampler_set_fir(r->st, fn);
}

void audiod_resampler_free(struct audiod_resampler *r) {
	if (r->st)
		speex_resampler_destroy(r->st);
	free(r->tmp);
	memset(r, 0, sizeof(*r));
}

void audiod_resampler_reset(struct audiod_resampler *r) {
	if (r->st) {
		speex_resampler_reset_mem(r->st);
		speex_resampler_skip_zeros(r->st);
	}
}

size_t audiod_resampler_max_out(const struct audiod_resampler *r, size_t n) {
	if (!r->st)
		return n;
	return (size_t)(((uint64_t)n * r->out_rate + r->in_rate - 1) / r->in_rate) + 2;
}

unsigned int audiod_resampler_latency(const struct audiod_resampler *r) {
	return r->st ? (unsigned int)speex_resampler_get_output_latency(r->st) : 0;
}

static void upmix(const int16_t *mono, size_t n, int16_t *out) {
	/* Backwards, so mono may be the first half of out. */
	for (size_t i = n; i-- > 0;) {
		out[2 * i] = mono[i];
		out[2 * i + 1] = mono[i];
	}
}

size_t audiod_resample(
        struct audiod_resampler *r, const int16_t *in, size_t n, int16_t *out, size_t out_cap) {
	spx_uint32_t in_len = (spx_uint32_t)n, out_len = (spx_uint32_t)out_cap;

	if (!r->st) {
		if (n > out_cap)
			n = out_cap;
		if (r->channels == 1)
			upmix(in, n, out);
		else if (out != in)
			memmove(out, in, n * 2 * sizeof(*out));
		return n;
	}
	if (r->channels == 2) {
		speex_resampler_process_interleaved_int(r->st, in, &in_len, out, &out_len);
		return out_len;
	}
	/* Mono: resample once into the first half of out, then spread it over both channels. */
	speex_resampler_process_int(r->st, 0, in, &in_len, out, &out_len);
	upmix(out, out_len, out);
	return out_len;
}

/* --- EQ ------------------------------------------------------------------------------------- */

const uint16_t audiod_eq_freqs[AUDIOD_EQ_BANDS] = {150, 400, 1000, 2500, 6000};

const int8_t audiod_eq_presets[AUDIOD_EQ_PRESETS][AUDIOD_EQ_BANDS] = {
        [AUDIOD_EQ_FLAT] = {0, 0, 0, 0, 0},
        [AUDIOD_EQ_BASS] = {6, 2, 0, 0, 0},
        [AUDIOD_EQ_TREBLE] = {0, 0, 0, 2, 6},
        [AUDIOD_EQ_VOCAL] = {-2, 0, 3, 2, -1},
        [AUDIOD_EQ_ROCK] = {4, 1, -2, 1, 4},
        [AUDIOD_EQ_CUSTOM] = {0, 0, 0, 0, 0},
        [AUDIOD_EQ_POP] = {-1, 2, 4, 2, -1},
        [AUDIOD_EQ_JAZZ] = {3, 1, -1, 1, 3},
        [AUDIOD_EQ_CLASSICAL] = {4, 3, -1, 2, 3},
};

const char *audiod_eq_name(unsigned int preset) {
	static const char *const names[AUDIOD_EQ_PRESETS] = {
	        "flat", "bass", "treble", "vocal", "rock", "custom", "pop", "jazz", "classical"};

	return preset < AUDIOD_EQ_PRESETS ? names[preset] : "?";
}

#define EQ_Q     28
#define EQ_ONE   (1 << EQ_Q)
#define EQ_SHIFT 8 /* samples inside the cascade carry 8 more bits than s16 */
#define PEAK_Q   0.9
#define PI       3.14159265358979323846

static int32_t q28(double v) {
	return (int32_t)round_l(v * EQ_ONE);
}

/* The audio EQ cookbook's (R. Bristow-Johnson) shelves with slope 1 and peaks. */
static void design(struct audiod_biquad *bq, unsigned int band, double gain_db, double rate) {
	double f = audiod_eq_freqs[band];
	double A = pow(10.0, gain_db / 40.0);
	double w0 = 2 * PI * f / rate, cw = cos(w0), sw = sin(w0);
	double b0, b1, b2, a0, a1, a2;

	if (f >= rate * 0.45) {
		bq->b0 = EQ_ONE;
		bq->b1 = bq->b2 = bq->a1 = bq->a2 = 0;
		return;
	}
	if (band == 0 || band == AUDIOD_EQ_BANDS - 1) {
		double alpha = sw / 2 * sqrt(2.0);
		double sa = 2 * sqrt(A) * alpha;

		if (band == 0) {
			b0 = A * ((A + 1) - (A - 1) * cw + sa);
			b1 = 2 * A * ((A - 1) - (A + 1) * cw);
			b2 = A * ((A + 1) - (A - 1) * cw - sa);
			a0 = (A + 1) + (A - 1) * cw + sa;
			a1 = -2 * ((A - 1) + (A + 1) * cw);
			a2 = (A + 1) + (A - 1) * cw - sa;
		} else {
			b0 = A * ((A + 1) + (A - 1) * cw + sa);
			b1 = -2 * A * ((A - 1) + (A + 1) * cw);
			b2 = A * ((A + 1) + (A - 1) * cw - sa);
			a0 = (A + 1) - (A - 1) * cw + sa;
			a1 = 2 * ((A - 1) - (A + 1) * cw);
			a2 = (A + 1) - (A - 1) * cw - sa;
		}
	} else {
		double alpha = sw / (2 * PEAK_Q);

		b0 = 1 + alpha * A;
		b1 = -2 * cw;
		b2 = 1 - alpha * A;
		a0 = 1 + alpha / A;
		a1 = -2 * cw;
		a2 = 1 - alpha / A;
	}
	bq->b0 = q28(b0 / a0);
	bq->b1 = q28(b1 / a0);
	bq->b2 = q28(b2 / a0);
	bq->a1 = q28(a1 / a0);
	bq->a2 = q28(a2 / a0);
}

void audiod_eq_init(struct audiod_eq *eq, unsigned int rate) {
	static const int8_t flat[AUDIOD_EQ_BANDS];

	memset(eq, 0, sizeof(*eq));
	eq->rate = rate;
	audiod_eq_set(eq, flat);
}

void audiod_eq_set(struct audiod_eq *eq, const int8_t gains[AUDIOD_EQ_BANDS]) {
	eq->active = 0;
	for (unsigned int b = 0; b < AUDIOD_EQ_BANDS; b++) {
		int g = gains[b];

		if (g > AUDIOD_EQ_DB_MAX)
			g = AUDIOD_EQ_DB_MAX;
		if (g < -AUDIOD_EQ_DB_MAX)
			g = -AUDIOD_EQ_DB_MAX;
		if (g != eq->gains[b] || eq->bq[b].b0 == 0) {
			eq->gains[b] = (int8_t)g;
			design(&eq->bq[b], b, g, eq->rate);
		}
		if (g == 0)
			memset(eq->z[b], 0, sizeof(eq->z[b]));
		else
			eq->active |= (uint8_t)(1u << b);
	}
}

void audiod_eq_reset(struct audiod_eq *eq) {
	memset(eq->z, 0, sizeof(eq->z));
}

static int32_t sat_q8(int64_t v) {
	const int64_t hi = (int64_t)32767 << EQ_SHIFT, lo = -((int64_t)32768 << EQ_SHIFT);

	return (int32_t)(v > hi ? hi : v < lo ? lo : v);
}

void audiod_eq_process(struct audiod_eq *eq, int16_t *frames, size_t n) {
	if (!eq->active)
		return;
	for (unsigned int ch = 0; ch < 2; ch++) {
		for (unsigned int b = 0; b < AUDIOD_EQ_BANDS; b++) {
			if (!(eq->active & (1u << b)))
				continue;
			const struct audiod_biquad *q = &eq->bq[b];
			int32_t *z = eq->z[b][ch];
			int32_t x1 = z[0], x2 = z[1], y1 = z[2], y2 = z[3];
			int16_t *s = frames + ch;

			for (size_t i = 0; i < n; i++, s += 2) {
				/* Each band reads and writes the frame as s16; inside a band the samples
				 * carry EQ_SHIFT more bits. */
				int32_t x0 = (int32_t)*s * (1 << EQ_SHIFT);
				int64_t acc = (int64_t)q->b0 * x0 + (int64_t)q->b1 * x1 + (int64_t)q->b2 * x2 -
				              (int64_t)q->a1 * y1 - (int64_t)q->a2 * y2;
				int32_t y0 = sat_q8((acc + (1 << (EQ_Q - 1))) >> EQ_Q);

				x2 = x1;
				x1 = x0;
				y2 = y1;
				y1 = y0;
				*s = (int16_t)((y0 + (1 << (EQ_SHIFT - 1))) >> EQ_SHIFT);
			}
			z[0] = x1;
			z[1] = x2;
			z[2] = y1;
			z[3] = y2;
		}
	}
}

double audiod_eq_response_db(const struct audiod_eq *eq, double freq) {
	double w = 2 * PI * freq / eq->rate, total = 0;

	for (unsigned int b = 0; b < AUDIOD_EQ_BANDS; b++) {
		const struct audiod_biquad *q = &eq->bq[b];
		double b0 = (double)q->b0 / EQ_ONE, b1 = (double)q->b1 / EQ_ONE,
		       b2 = (double)q->b2 / EQ_ONE, a1 = (double)q->a1 / EQ_ONE,
		       a2 = (double)q->a2 / EQ_ONE;
		double nr = b0 + b1 * cos(w) + b2 * cos(2 * w), ni = -(b1 * sin(w) + b2 * sin(2 * w));
		double dr = 1 + a1 * cos(w) + a2 * cos(2 * w), di = -(a1 * sin(w) + a2 * sin(2 * w));

		if (!(eq->active & (1u << b)))
			continue;
		total += 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
	}
	return total;
}

/* --- Volume ---------------------------------------------------------------------------------- */

void audiod_volume_map(
        const int16_t step_db10[AUDIOD_STEPS + 1], unsigned int level, struct audiod_volume *out) {
	int lo = step_db10[2], hi = step_db10[AUDIOD_STEPS];
	int target;
	unsigned int s;

	if (level == 0) {
		out->step = 1;
		out->gain = 0;
		out->db10 = -1000;
		return;
	}
	if (level > AUDIOD_VOLUME_MAX)
		level = AUDIOD_VOLUME_MAX;
	target = lo + (int)(((long)(hi - lo) * (long)(level - 1) * 2 + (AUDIOD_VOLUME_MAX - 1)) /
	                      (2 * (AUDIOD_VOLUME_MAX - 1)));
	for (s = 2; s < AUDIOD_STEPS && step_db10[s] < target; s++)
		;
	out->step = (uint8_t)s;
	out->db10 = (int16_t)target;
	out->gain = (uint16_t)round_l(32768.0 * pow(10.0, (target - step_db10[s]) / 200.0));
}

void audiod_gain(int16_t *samples, size_t n, uint16_t gain_q15) {
	if (gain_q15 >= 32768)
		return;
	for (size_t i = 0; i < n; i++)
		samples[i] = (int16_t)(((int32_t)samples[i] * gain_q15 + (1 << 14)) >> 15);
}

/* --- Beeps ----------------------------------------------------------------------------------- */

static const struct audiod_beep_part beep_key[] = {{1000, 25}};
static const struct audiod_beep_part beep_confirm[] = {{880, 60}, {1320, 80}};
static const struct audiod_beep_part beep_error[] = {{440, 120}, {0, 60}, {440, 120}};
static const struct audiod_beep_part beep_warning[] = {{660, 150}};

static const struct {
	const struct audiod_beep_part *parts;
	unsigned int n;
} beeps[AUDIOD_BEEPS] = {
        {beep_key, 1},
        {beep_confirm, 2},
        {beep_error, 3},
        {beep_warning, 1},
};

#define BEEP_AMP  8192 /* -12 dBFS peak */
#define LEVEL_DB  2.5  /* between beep levels */
#define DUCK_Q15  8192 /* music at -12 dB under a beep */
#define FADE_MS   3
#define SINE_BITS 8

static int16_t sine[(1 << SINE_BITS) + 1];

static void sine_init(void) {
	if (sine[1 << (SINE_BITS - 2)])
		return;
	for (unsigned int i = 0; i <= 1u << SINE_BITS; i++)
		sine[i] = (int16_t)round_l(32767.0 * sin(2 * PI * i / (1 << SINE_BITS)));
}

unsigned int audiod_beep_ms(unsigned int id) {
	unsigned int ms = 0;

	if (id >= AUDIOD_BEEPS)
		return 0;
	for (unsigned int i = 0; i < beeps[id].n; i++)
		ms += beeps[id].parts[i].ms;
	return ms;
}

const struct audiod_beep_part *audiod_beep_parts(unsigned int id, unsigned int *n) {
	if (id >= AUDIOD_BEEPS)
		return NULL;
	*n = beeps[id].n;
	return beeps[id].parts;
}

static void part_start(struct audiod_beep_gen *b) {
	b->pos = 0;
	b->len = (uint32_t)((uint64_t)b->part->ms * b->rate / 1000);
	b->phase = 0;
	b->inc = (uint32_t)(((uint64_t)b->part->freq << 32) / b->rate);
}

void audiod_beep_init(struct audiod_beep_gen *b) {
	memset(b, 0, sizeof(*b));
	b->duck = 32768;
}

/* The peak of a beep at a level (1 .. AUDIOD_BEEP_LEVELS, 0 the loudest). */
static int32_t level_amp(unsigned int level) {
	return level ? (int32_t)round_l(
	                       BEEP_AMP * pow(10.0, -LEVEL_DB * (AUDIOD_BEEP_LEVELS - level) / 20.0))
	             : BEEP_AMP;
}

void audiod_beep_start(struct audiod_beep_gen *b, unsigned int id, unsigned int rate) {
	unsigned int level = id >> 8;

	id &= 0xFF;
	if (id >= AUDIOD_BEEPS || level > AUDIOD_BEEP_LEVELS || rate == 0)
		return;
	sine_init();
	b->amp = level_amp(level);
	b->rate = rate;
	b->part = beeps[id].parts;
	b->parts_left = beeps[id].n;
	part_start(b);
}

void audiod_tone_start(struct audiod_beep_gen *b, uint32_t tone, unsigned int rate) {
	unsigned int freq = AUDIOD_TONE_FREQ(tone), ms = AUDIOD_TONE_MS(tone);
	unsigned int level = AUDIOD_TONE_LEVEL(tone);

	if (level > AUDIOD_BEEP_LEVELS || rate == 0 || ms == 0 || freq >= rate / 2)
		return;
	sine_init();
	b->amp = level_amp(level);
	b->rate = rate;
	b->tone.freq = (uint16_t)freq;
	b->tone.ms = (uint16_t)ms;
	b->part = &b->tone;
	b->parts_left = 1;
	part_start(b);
}

bool audiod_beep_active(const struct audiod_beep_gen *b) {
	return b->part != NULL || b->duck < 32768;
}

void audiod_beep_mix(struct audiod_beep_gen *b, int16_t *frames, size_t n) {
	uint32_t fade = b->rate ? b->rate * FADE_MS / 1000 : 1;
	/* The duck ramps over about 5 ms. */
	int32_t duck_step =
	        b->rate ? (32768 - DUCK_Q15) / (int32_t)(b->rate * 5 / 1000 + 1) + 1 : 32768;

	for (size_t i = 0; i < n; i++) {
		int32_t tone = 0, target = b->part ? DUCK_Q15 : 32768, duck = b->duck;

		if (duck > target)
			duck = duck - duck_step < target ? target : duck - duck_step;
		else if (duck < target)
			duck = duck + duck_step > target ? target : duck + duck_step;
		b->duck = (uint16_t)duck;
		if (b->part) {
			if (b->part->freq) {
				uint32_t idx = b->phase >> (32 - SINE_BITS);
				int32_t frac = (int32_t)((b->phase >> (16 - SINE_BITS)) & 0xFFFF);
				int32_t s = sine[idx] + (((sine[idx + 1] - sine[idx]) * frac) >> 16);
				uint32_t edge = b->pos < b->len - b->pos ? b->pos : b->len - b->pos;
				int32_t amp = edge < fade ? (int32_t)(b->amp * edge / fade) : b->amp;

				tone = (s * amp) >> 15;
				b->phase += b->inc;
			}
			if (++b->pos >= b->len) {
				if (--b->parts_left) {
					b->part++;
					part_start(b);
				} else {
					b->part = NULL;
				}
			}
		}
		for (unsigned int ch = 0; ch < 2; ch++) {
			int32_t v = (((int32_t)frames[2 * i + ch] * b->duck) >> 15) + tone;

			frames[2 * i + ch] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		}
	}
}
