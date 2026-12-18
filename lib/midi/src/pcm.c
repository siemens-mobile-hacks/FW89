/* SPDX-License-Identifier: MIT */
/*
 * An ARM software synth for phones whose DSP synth FW89 doesn't drive (the SGOLD S65/S66,
 * doc/audiod.md "MIDI"): two-operator FM, one patch per General MIDI family, and noise and
 * swept-sine drums. Mono PCM at the caller's rate.
 */
#include <errno.h>
#include <string.h>

#include "midi/midi.h"

#define SINE_BITS  10
#define SINE_SIZE  (1u << SINE_BITS)
#define ENV_ONE    (1 << 24)
#define ENV_FLOOR  (ENV_ONE >> 8) /* -48 dB: the voice ends */
#define DRUM_CH    9

static int16_t sine[SINE_SIZE];

/* Taylor series around 0 after folding into [-pi/2, pi/2]: well under one LSB at 16 bits. */
static double sin_small(double x) {
	double x2 = x * x, term = x, sum = x;

	for (int n = 1; n < 9; n++) {
		term *= -x2 / ((2 * n) * (2 * n + 1));
		sum += term;
	}
	return sum;
}

static void sine_init(void) {
	const double pi = 3.14159265358979323846;

	if (sine[SINE_SIZE / 4])
		return;
	for (unsigned i = 0; i < SINE_SIZE; i++) {
		double x = 2 * pi * i / SINE_SIZE;
		if (x > pi)
			x -= 2 * pi;
		if (x > pi / 2)
			x = pi - x;
		else if (x < -pi / 2)
			x = -pi - x;
		sine[i] = (int16_t)(32767 * sin_small(x));
	}
}

static inline int32_t sin_at(uint32_t phase) {
	return sine[phase >> (32 - SINE_BITS)];
}

/* GM families (program / 8): modulator ratio in halves, index in 1/256 rad, ADSR. */
struct patch {
	uint8_t ratio2;
	uint16_t index;
	uint16_t attack_ms, decay_ms;
	uint8_t sustain; /* of 255 */
	uint16_t release_ms;
};

static const struct patch patches[16] = {
        {2, 384, 2, 1200, 0, 300},   /* piano */
        {7, 512, 1, 800, 0, 400},    /* chromatic percussion */
        {4, 200, 5, 50, 220, 80},    /* organ */
        {2, 300, 2, 900, 0, 150},    /* guitar */
        {2, 256, 3, 600, 60, 100},   /* bass */
        {2, 150, 80, 200, 200, 250}, /* strings */
        {2, 150, 60, 200, 200, 300}, /* ensemble */
        {2, 460, 30, 150, 190, 120}, /* brass */
        {4, 300, 20, 100, 200, 100}, /* reed */
        {2, 80, 40, 100, 210, 120},  /* pipe */
        {2, 512, 5, 100, 200, 100},  /* synth lead */
        {2, 200, 150, 300, 200, 400}, /* synth pad */
        {6, 384, 50, 500, 120, 400}, /* synth effects */
        {6, 384, 2, 700, 0, 200},    /* ethnic */
        {3, 512, 1, 300, 0, 100},    /* percussive */
        {5, 768, 10, 400, 80, 200},  /* sound effects */
};

enum { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };

static uint32_t rate_coef(const struct midi_pcm *p, uint32_t ms) {
	uint32_t samples = ms * p->rate / 1000u;

	return samples ? 65536u / samples + 1 : 65536u;
}

static uint32_t key_inc(const struct midi_pcm *p, int key, int cents) {
	/* 2^32 / rate * f, with f = 440 * 2^((key - 69 + cents / 100) / 12). */
	static const uint16_t semis[12] = {32768, 34716, 36781, 38968, 41285, 43740, 46341, 49097,
	        52016, 55109, 58386, 61858};
	int total = (key - 69) * 100 + cents + 120000;
	int semi = total / 100, frac = total % 100;
	int octave = semi / 12 - 100;
	uint64_t ratio = semis[semi % 12];

	ratio = ratio * (100000u + (uint32_t)frac * 578u) / 100000u;
	uint64_t inc = (uint64_t)440 * 2 * ratio * (1ull << 32) / p->rate;
	inc >>= 16;
	if (octave >= 0)
		inc <<= octave;
	else
		inc >>= -octave;
	return (uint32_t)inc;
}

static int bend_cents(const struct midi_pcm_channel *c) {
	return ((int)c->bend - 8192) * c->range * 100 / 8192;
}

static void channel_reset(struct midi_pcm_channel *c, bool drum) {
	*c = (struct midi_pcm_channel){
	        .volume = 100, .expression = 127, .bend = 8192, .range = 2, .rpn = 0x7F7F, .drum = drum};
}

static void voices_off(struct midi_pcm *p) {
	memset(p->voices, 0, sizeof(p->voices));
}

static void reset(struct midi_pcm *p) {
	for (int i = 0; i < 16; i++)
		channel_reset(&p->channels[i], i == DRUM_CH);
	voices_off(p);
	p->frame = 0;
	p->have_ev = p->file_done = false;
	p->tail = 0;
	midi_rewind(&p->file);
}

int midi_pcm_open(struct midi_pcm *p, const uint8_t *data, size_t len, uint32_t rate) {
	if (rate < 8000 || rate > 48000)
		return -EINVAL;
	memset(p, 0, sizeof(*p));
	sine_init();
	p->rate = rate;
	p->master = 127;
	p->noise = 0x12345678u;
	int err = midi_open(&p->file, data, len);
	if (err)
		return err;
	reset(p);
	return 0;
}

static int32_t level(const struct midi_pcm *p, const struct midi_pcm_channel *c, uint8_t vel) {
	uint32_t a = (uint32_t)vel * c->volume * c->expression * p->master;

	/* 127^4 >> 13 is about 31,750: Q15. A square law on the channel's part, as volume pedals. */
	return (int32_t)((a >> 13) * c->volume / 127u);
}

static struct midi_pcm_voice *allocate(struct midi_pcm *p, uint8_t ch, uint8_t key) {
	struct midi_pcm_voice *best = NULL;

	for (int i = 0; i < MIDI_PCM_VOICES; i++) {
		struct midi_pcm_voice *v = &p->voices[i];
		if (v->stage != OFF && v->ch == ch && v->key == key)
			return v;
	}
	for (int i = 0; i < MIDI_PCM_VOICES; i++) {
		struct midi_pcm_voice *v = &p->voices[i];
		if (v->stage == OFF)
			return v;
		/* The quietest released voice, else the oldest. */
		if (!best || (v->stage == RELEASE && (best->stage != RELEASE || v->env < best->env)) ||
		        (v->stage != RELEASE && best->stage != RELEASE && v->age < best->age))
			best = v;
	}
	return best;
}

static void drum_on(struct midi_pcm *p, struct midi_pcm_voice *v, uint8_t key) {
	uint32_t decay = 80, tone = 0, noise = 200;
	int pitch = 0;

	switch (key) {
		case 35: case 36: decay = 250; tone = 255; noise = 0; pitch = 31; break;
		case 38: case 40: decay = 150; tone = 110; noise = 200; pitch = 54; break;
		case 41: case 43: case 45: case 47: case 48: case 50:
			decay = 300; tone = 255; noise = 20; pitch = 36 + (key - 41); break;
		case 42: case 44: decay = 40; noise = 150; break;
		case 46: decay = 300; noise = 130; break;
		case 49: case 52: case 55: case 57: decay = 900; noise = 140; break;
		case 51: case 53: case 59: decay = 600; noise = 90; tone = 40; pitch = 96; break;
		default: break;
	}
	v->drum = true;
	v->tone = (uint8_t)tone;
	v->noise_mix = (uint8_t)noise;
	v->inc = tone ? key_inc(p, pitch + 12, 0) : 0;
	v->sweep = tone && pitch < 60;
	v->decay = rate_coef(p, decay);
	v->release = v->decay;
	v->stage = DECAY;
	v->env = ENV_ONE;
	v->sustain = 0;
}

static void note_on(struct midi_pcm *p, uint8_t ch, uint8_t key, uint8_t vel) {
	struct midi_pcm_channel *c = &p->channels[ch];
	struct midi_pcm_voice *v = allocate(p, ch, key);

	memset(v, 0, sizeof(*v));
	v->ch = ch;
	v->key = key;
	v->vel = vel;
	v->age = ++p->ages;
	v->amp = level(p, c, vel);
	if (c->drum) {
		drum_on(p, v, key);
		return;
	}
	const struct patch *pa = &patches[c->program >> 3];
	v->inc = key_inc(p, key, bend_cents(c));
	v->mratio2 = pa->ratio2;
	v->mdepth = (uint32_t)pa->index * 81u;
	v->attack = (uint32_t)ENV_ONE / (pa->attack_ms * p->rate / 1000u + 1);
	v->decay = rate_coef(p, pa->decay_ms);
	/* Five time constants reach the floor: release_ms is the length of the tail. */
	v->release = rate_coef(p, pa->release_ms / 5u + 1);
	v->sustain = (int32_t)pa->sustain << 16;
	v->stage = ATTACK;
}

static void release(struct midi_pcm_voice *v) {
	if (v->stage != OFF && !v->drum)
		v->stage = RELEASE;
}

static void note_off(struct midi_pcm *p, uint8_t ch, uint8_t key) {
	for (int i = 0; i < MIDI_PCM_VOICES; i++) {
		struct midi_pcm_voice *v = &p->voices[i];
		if (v->stage == OFF || v->ch != ch || v->key != key || v->stage == RELEASE)
			continue;
		if (p->channels[ch].sustain)
			v->held = true;
		else
			release(v);
	}
}

static void channel_voices(struct midi_pcm *p, uint8_t ch, bool bend, bool level_change) {
	struct midi_pcm_channel *c = &p->channels[ch];

	for (int i = 0; i < MIDI_PCM_VOICES; i++) {
		struct midi_pcm_voice *v = &p->voices[i];
		if (v->stage == OFF || v->ch != ch)
			continue;
		if (bend && !v->drum)
			v->inc = key_inc(p, v->key, bend_cents(c));
		if (level_change)
			v->amp = level(p, c, v->vel);
	}
}

static void controller(struct midi_pcm *p, uint8_t ch, uint8_t cc, uint8_t value) {
	struct midi_pcm_channel *c = &p->channels[ch];

	switch (cc) {
		case 6:
			if (c->rpn == 0)
				c->range = value > 24 ? 24 : value;
			break;
		case 7:
			c->volume = value;
			channel_voices(p, ch, false, true);
			break;
		case 11:
			c->expression = value;
			channel_voices(p, ch, false, true);
			break;
		case 64:
			c->sustain = value >= 64;
			if (!c->sustain)
				for (int i = 0; i < MIDI_PCM_VOICES; i++)
					if (p->voices[i].ch == ch && p->voices[i].held) {
						p->voices[i].held = false;
						release(&p->voices[i]);
					}
			break;
		case 100:
			c->rpn = (uint16_t)((c->rpn & 0x7F00) | value);
			break;
		case 101:
			c->rpn = (uint16_t)((c->rpn & 0x7F) | value << 8);
			break;
		case 98:
		case 99:
			c->rpn = 0x7F7F;
			break;
		case 120:
		case 123:
			for (int i = 0; i < MIDI_PCM_VOICES; i++)
				if (p->voices[i].ch == ch) {
					p->voices[i].held = false;
					if (cc == 120)
						p->voices[i].stage = OFF;
					else
						release(&p->voices[i]);
				}
			break;
		case 121: {
			uint8_t program = c->program;
			channel_reset(c, ch == DRUM_CH);
			c->program = program;
			channel_voices(p, ch, true, true);
			break;
		}
		default:
			break;
	}
}

static void event(struct midi_pcm *p, const struct midi_event *ev, bool silent) {
	if (ev->kind != MIDI_EV_CHANNEL)
		return;
	uint8_t ch = ev->status & 0x0F;

	switch (ev->status & 0xF0) {
		case 0x80:
		case 0x90:
			/* Velocity 0 is a note-off. */
			if ((ev->status & 0xF0) == 0x90 && ev->d2) {
				if (!silent)
					note_on(p, ch, ev->d1, ev->d2);
			} else {
				note_off(p, ch, ev->d1);
			}
			break;
		case 0xB0:
			controller(p, ch, ev->d1, ev->d2);
			break;
		case 0xC0:
			p->channels[ch].program = ev->d1;
			break;
		case 0xE0:
			p->channels[ch].bend = (uint16_t)(ev->d1 | ev->d2 << 7);
			channel_voices(p, ch, true, false);
			break;
		default:
			break;
	}
}

static uint64_t ev_frame(const struct midi_pcm *p) {
	return p->ev.us * p->rate / 1000000u;
}

static void fetch(struct midi_pcm *p) {
	if (p->have_ev || p->file_done)
		return;
	if (midi_next(&p->file, &p->ev) > 0)
		p->have_ev = true;
	else
		p->file_done = true;
}

static inline uint32_t noise(struct midi_pcm *p) {
	p->noise = p->noise * 1664525u + 1013904223u;
	return p->noise;
}

/* One voice into acc[0..n). Envelope steps once per sample. */
static void voice_render(struct midi_pcm *p, struct midi_pcm_voice *v, int32_t *acc, size_t n) {
	for (size_t i = 0; i < n && v->stage != OFF; i++) {
		switch (v->stage) {
			case ATTACK:
				v->env += (int32_t)v->attack;
				if (v->env >= ENV_ONE) {
					v->env = ENV_ONE;
					v->stage = DECAY;
				}
				break;
			case DECAY:
				v->env -= (int32_t)(((int64_t)(v->env - v->sustain) * v->decay) >> 16);
				if (v->env - v->sustain < ENV_FLOOR) {
					v->env = v->sustain;
					v->stage = v->sustain ? SUSTAIN : OFF;
				}
				break;
			case RELEASE:
				v->env -= (int32_t)(((int64_t)v->env * v->release) >> 16);
				if (v->env < ENV_FLOOR)
					v->stage = OFF;
				break;
			default:
				break;
		}
		int32_t s;
		if (v->drum) {
			int32_t t = v->tone ? sin_at(v->phase) * v->tone >> 8 : 0;
			int32_t z = v->noise_mix ? ((int32_t)(noise(p) >> 16) - 32768) * v->noise_mix >> 8 : 0;
			v->phase += v->inc;
			if (v->sweep && (++v->ticks & 31) == 0)
				v->inc -= v->inc >> 8;
			s = t + z;
		} else {
			uint32_t mod = (uint32_t)sin_at(v->mphase) * (v->mdepth * (uint32_t)(v->env >> 12) >> 12);
			s = sin_at(v->phase + mod);
			v->phase += v->inc;
			v->mphase += v->inc / 2u * v->mratio2;
		}
		int32_t e = v->env >> 9; /* Q15 */
		acc[i] += (int32_t)(((int64_t)s * e >> 15) * v->amp >> 15);
	}
}

static void render(struct midi_pcm *p, int32_t *acc, size_t n) {
	memset(acc, 0, n * sizeof(*acc));
	for (int i = 0; i < MIDI_PCM_VOICES; i++)
		if (p->voices[i].stage != OFF)
			voice_render(p, &p->voices[i], acc, n);
}

static bool sounding(const struct midi_pcm *p) {
	for (int i = 0; i < MIDI_PCM_VOICES; i++)
		if (p->voices[i].stage != OFF)
			return true;
	return false;
}

size_t midi_pcm_render(struct midi_pcm *p, int16_t *out, size_t frames) {
	int32_t acc[64];
	size_t done = 0;

	while (done < frames) {
		fetch(p);
		if (p->have_ev && ev_frame(p) <= p->frame) {
			event(p, &p->ev, false);
			p->have_ev = false;
			continue;
		}
		if (p->file_done) {
			/* The release tails, at most two seconds of them. */
			if (!sounding(p) || p->tail >= 2 * p->rate)
				break;
		}
		size_t n = frames - done;
		if (n > 64)
			n = 64;
		if (p->have_ev && ev_frame(p) - p->frame < n)
			n = (size_t)(ev_frame(p) - p->frame);
		render(p, acc, n);
		for (size_t i = 0; i < n; i++) {
			/* About four voices at full level before clipping. */
			int32_t s = acc[i] >> 2;
			out[done + i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
		}
		done += n;
		p->frame += n;
		if (p->file_done)
			p->tail += (uint32_t)n;
	}
	return done;
}

void midi_pcm_seek(struct midi_pcm *p, uint32_t ms) {
	uint64_t target = (uint64_t)ms * p->rate / 1000u;

	reset(p);
	for (;;) {
		fetch(p);
		if (!p->have_ev || ev_frame(p) >= target)
			break;
		event(p, &p->ev, true);
		p->have_ev = false;
	}
	voices_off(p);
	p->frame = target;
}

uint32_t midi_pcm_position_ms(const struct midi_pcm *p) {
	return (uint32_t)(p->frame * 1000u / p->rate);
}
