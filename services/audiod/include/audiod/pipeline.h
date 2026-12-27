/* SPDX-License-Identifier: MIT */
/*
 * audiod's signal path (doc/audiod.md, "Pipeline"), without threads or the DSP, so that the
 * host can run exactly what the phone runs:
 *
 *   decoder (s16, source rate, 1-2 ch) -> resampler to the output rate -> stereo
 *     -> [PCM ring] -> EQ -> beep mix -> volume -> DSP (32, 44.1 or 48 kHz stereo)
 *
 * All sample buffers are interleaved signed 16-bit, left first.
 */
#ifndef FW89_AUDIOD_PIPELINE_H
#define FW89_AUDIOD_PIPELINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audiod/audiod.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The DSP rate a source rate plays at: the source rate itself if it is 32, 44.1 or 48 kHz;
 * otherwise the smallest of those that is an integer multiple or divisor of it and not below it
 * (8, 16 -> 32 kHz; 11.025, 22.05 -> 44.1; 12, 24 -> 48; 88.2 -> 44.1; 96, 192 -> 48);
 * otherwise the smallest one above it, or 48 kHz.
 */
unsigned int audiod_out_rate(unsigned int src_rate);

/* Source rate and channels to stereo at the output rate (SpeexDSP, fixed point). */
#define AUDIOD_RESAMPLE_QUALITY 4

struct audiod_resampler {
	void *st; /* NULL when the rates are equal */
	unsigned int in_rate, out_rate, channels;
	int16_t *tmp; /* mono resampler output before upmixing */
	size_t tmp_frames;
	struct audiod_mono_rs *fast; /* instead of st (audiod_resampler_init_mono(), _short()) */
};

int audiod_resampler_init(struct audiod_resampler *r, unsigned int in_rate, unsigned int channels,
        unsigned int out_rate);
/*
 * For mono downsampling and 8/16 kHz speech to 44.1 kHz: a polyphase table with one
 * phase per output position, where SpeexDSP interpolates between phases at four times the work
 * (doc/audiod.md "SGOLD's speaker"). limited: the source has nothing above out_rate / 2
 * (dec_set_mono()), so the filter only has to reject images and is short. Other rate pairs get
 * audiod_resampler_init()'s.
 */
int audiod_resampler_init_mono(
        struct audiod_resampler *r, unsigned int in_rate, unsigned int out_rate, bool limited);
/*
 * Mono or stereo through such a table with 32 taps, for a CPU without room for SpeexDSP: half its
 * taps, each row read once for both channels (doc/audiod.md "Resampler").
 */
int audiod_resampler_init_short(struct audiod_resampler *r, unsigned int in_rate,
        unsigned int channels, unsigned int out_rate);
/* Each channel has 63 history samples before count new inputs. Process
 * whole groups of phases outputs with 64 taps per phase and return the
 * number of input samples consumed. The ARM handles any remainder. */
typedef unsigned (*audiod_fir_fn)(const int16_t *taps, unsigned phases, const int16_t *in,
        unsigned count, int16_t *out, unsigned stride);
void audiod_resampler_set_fir(struct audiod_resampler *r, audiod_fir_fn fn);
void audiod_resampler_free(struct audiod_resampler *r);
void audiod_resampler_reset(struct audiod_resampler *r);
/* The most output frames n input frames can give. */
size_t audiod_resampler_max_out(const struct audiod_resampler *r, size_t n);
/*
 * Resamples n frames of in (r->channels interleaved) to out as stereo; returns the frames
 * written (at most out_cap). All input is consumed when out_cap >= max_out(n).
 */
size_t audiod_resample(
        struct audiod_resampler *r, const int16_t *in, size_t n, int16_t *out, size_t out_cap);

/* EQ: five biquads per channel (low shelf, three peaks, high shelf), fixed point. */
struct audiod_biquad {
	int32_t b0, b1, b2, a1, a2; /* Q28 */
};

struct audiod_eq {
	unsigned int rate;
	uint8_t active; /* bands whose gain isn't 0 */
	int8_t gains[AUDIOD_EQ_BANDS];
	struct audiod_biquad bq[AUDIOD_EQ_BANDS];
	int32_t z[AUDIOD_EQ_BANDS][2][4]; /* per band and channel: x1, x2, y1, y2 (Q8 samples) */
};

void audiod_eq_init(struct audiod_eq *eq, unsigned int rate);
/* Band gains in dB (clamped to +-AUDIOD_EQ_DB_MAX); keeps the filter state. */
void audiod_eq_set(struct audiod_eq *eq, const int8_t gains[AUDIOD_EQ_BANDS]);
void audiod_eq_reset(struct audiod_eq *eq);
/* In place, n stereo frames, with saturation. */
void audiod_eq_process(struct audiod_eq *eq, int16_t *frames, size_t n);
/* The designed magnitude response in dB at freq (for tests and the documentation). */
double audiod_eq_response_db(const struct audiod_eq *eq, double freq);

/*
 * Volume: AUDIOD_VOLUME_MAX + 1 levels, 0 = mute, the others evenly spaced in dB between the
 * quietest and the loudest output step. step_db10[s] is the output's gain at PMIC step s
 * (1..AUDIO_VOLUME_STEPS, index 0 unused) in tenths of a dB; step 1 is mute. A level gets the
 * quietest step at or above its target, and a digital gain (Q15, <= 1) makes up the rest.
 */
#define AUDIOD_STEPS 16

struct audiod_volume {
	uint8_t step;  /* 1 .. AUDIOD_STEPS */
	uint16_t gain; /* Q15, 32768 = 0 dB */
	int16_t db10;  /* target level, tenths of a dB */
};

void audiod_volume_map(
        const int16_t step_db10[AUDIOD_STEPS + 1], unsigned int level, struct audiod_volume *out);
/* In place, Q15 gain with rounding. */
void audiod_gain(int16_t *samples, size_t n, uint16_t gain_q15);

/* Beeps: short tones mixed over the music, which is ducked while one plays. */
struct audiod_beep_part {
	uint16_t freq; /* 0: silence */
	uint16_t ms;
};

struct audiod_beep_gen {
	unsigned int rate;
	struct audiod_beep_part tone;        /* a tone's one part (audiod_tone_start) */
	const struct audiod_beep_part *part; /* NULL when idle */
	unsigned int parts_left;
	uint32_t pos, len;   /* samples into the current part */
	uint32_t phase, inc; /* 2^32 per turn */
	uint16_t duck;       /* the music's gain, Q15, ramped */
	int32_t amp;         /* the tone's peak */
};

void audiod_beep_init(struct audiod_beep_gen *b);
/* id: enum audiod_beep, with its level in bits 8-15 (AUDIOD_REQ_BEEP's value). */
void audiod_beep_start(struct audiod_beep_gen *b, unsigned int id, unsigned int rate);
/* tone: AUDIOD_REQ_TONE's value (audiod.h); it replaces a beep or tone that plays. */
void audiod_tone_start(struct audiod_beep_gen *b, uint32_t tone, unsigned int rate);
/* True while a beep plays or the music's duck hasn't ramped back. */
bool audiod_beep_active(const struct audiod_beep_gen *b);
/* Mixes the beep into n stereo frames, ducking the music by 12 dB under it. */
void audiod_beep_mix(struct audiod_beep_gen *b, int16_t *frames, size_t n);
/* Total length of a beep in ms. */
unsigned int audiod_beep_ms(unsigned int id);
/* A beep's parts (id without its level), NULL for an unknown one. */
/* A ringtone's id for the calls above (enum audiod_ring_tone). */
#define AUDIOD_BEEP_RING(tone) (AUDIOD_BEEPS + (tone))
const struct audiod_beep_part *audiod_beep_parts(unsigned int id, unsigned int *n);

#ifdef __cplusplus
}
#endif

#endif
