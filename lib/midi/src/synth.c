/* SPDX-License-Identifier: MIT */
/*
 * MIDI events to the DSP synth's records (doc/hw/dsp-midi.md facts 7-15): voice allocation,
 * zones, pitch and level. The records are queued in groups (a melodic note-on is a key-on and
 * its pitch, which stay in one lane) and taken out one lane per 5 ms slot.
 */
#include <string.h>

#include "midi/midi.h"

#define DRUM_CHANNEL 9
#define DRUM_INDEX   0x300u
#define DRUM_FIRST   27
#define DRUM_LAST    87
#define ZONE_SLOTS   5 /* searched by top key; slot 5 holds the alternate zone */
#define ALT_SLOT     5
#define MOD_START    0xFFu
#define RPN_NONE     0x7Fu

/* round(344.9 * 2^(k/12)): the 12 semitones from C and the next C (fact 9). */
static const uint16_t fnum_table[13] = {
        345, 365, 387, 410, 435, 460, 488, 517, 547, 580, 615, 651, 690};

/* 0 below 2, else floor(2.71 * sqrt(x) + 1.18): FW89's fit of the level curve (fact 10). */
static const uint8_t level_curve[128] = {0, 0, 5, 5, 6, 7, 7, 8, 8, 9, 9, 10, 10, 10, 11, 11, 12,
        12, 12, 12, 13, 13, 13, 14, 14, 14, 14, 15, 15, 15, 16, 16, 16, 16, 16, 17, 17, 17, 17, 18,
        18, 18, 18, 18, 19, 19, 19, 19, 19, 20, 20, 20, 20, 20, 21, 21, 21, 21, 21, 21, 22, 22, 22,
        22, 22, 23, 23, 23, 23, 23, 23, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 26, 26,
        26, 26, 26, 26, 26, 27, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 28, 28, 28, 29, 29, 29,
        29, 29, 29, 29, 29, 30, 30, 30, 30, 30, 30, 30, 30, 31, 31, 31, 31, 31, 31};

static uint16_t zword(const struct midi_synth *s, uint16_t zone, unsigned int i) {
	return zone + i < s->bank.words ? s->bank.table[zone + i] : 0;
}

static uint16_t index_word(const struct midi_synth *s, size_t i) {
	return i < MIDI_BANK_INDEX && i < s->bank.words ? s->bank.table[i] : 0;
}

static bool zone_ok(const struct midi_synth *s, uint16_t zone) {
	return zone >= MIDI_BANK_INDEX && zone + MIDI_ZONE_WORDS <= s->bank.words;
}

static unsigned int zone_type(const struct midi_synth *s, uint16_t zone) {
	return zword(s, zone, 1) >> 13;
}

/* The melodic zone for program and key (fact 13), 0 if there's none. */
static uint16_t melodic_zone(const struct midi_synth *s, unsigned int program, unsigned int key) {
	uint16_t zone = 0;

	for (unsigned int i = 0; i < ZONE_SLOTS; i++) {
		uint16_t z = index_word(s, program * 6 + i);

		if (!zone_ok(s, z))
			break;
		zone = z;
		if (((zword(s, z, 0) >> 8) & 0x7F) >= key)
			break;
	}
	if (!zone)
		return 0;
	unsigned int type = zone_type(s, zone);
	uint16_t z2 = zword(s, zone, 2), z6 = zword(s, zone, 6);

	if ((type == 2 || type == 3) &&
	        ((z6 & 7u) | ((z2 >> 1) & 0x78u)) >= MIDI_ALT_THRESHOLD) {
		uint16_t alt = index_word(s, program * 6 + ALT_SLOT);

		if (zone_ok(s, alt))
			zone = alt;
	}
	return zone;
}

static uint16_t drum_zone(const struct midi_synth *s, unsigned int key) {
	if (key < DRUM_FIRST || key > DRUM_LAST)
		return 0;
	uint16_t z = index_word(s, DRUM_INDEX + key * 6);

	return zone_ok(s, z) ? z : 0;
}

/* Keys that cut each other share a voice (fact 14). */
static uint8_t drum_group(uint8_t key) {
	switch (key) {
		case 44:
		case 46:
			return 42;
		case 74:
			return 73;
		case 79:
			return 78;
		case 81:
			return 80;
		case 87:
			return 86;
		case 29:
			return 28;
		default:
			return key;
	}
}

/* FW89's drum kit pans: toms spread from left to right, hi-hats and ride right, crash left. */
static uint8_t drum_pan(uint8_t key) {
	switch (key) {
		case 41:
			return 44;
		case 43:
			return 52;
		case 45:
			return 60;
		case 47:
			return 68;
		case 48:
			return 76;
		case 50:
			return 84;
		case 42:
		case 44:
		case 46:
		case 51:
		case 59:
			return 84;
		case 49:
		case 57:
			return 44;
		default:
			return 64;
	}
}

/* --- The queue ------------------------------------------------------------------------------- */

/* A group: a header (length, offset of its last sub-command), then the words. */
static void push(struct midi_synth *s, const uint16_t *w, unsigned int n, unsigned int last) {
	if (s->silent)
		return;
	if (MIDI_QUEUE_WORDS - (s->head - s->tail) < n + 1) {
		s->dropped++;
		return;
	}
	s->queue[s->head++ % MIDI_QUEUE_WORDS] = (uint16_t)(n | last << 8);
	for (unsigned int i = 0; i < n; i++)
		s->queue[s->head++ % MIDI_QUEUE_WORDS] = w[i];
}

bool midi_synth_pending(const struct midi_synth *s) {
	return s->head != s->tail;
}

void midi_synth_lane(struct midi_synth *s, uint16_t lane[MIDI_LANE_WORDS]) {
	unsigned int pos = 0, last = 0;

	memset(lane, 0, MIDI_LANE_WORDS * sizeof(lane[0]));
	while (s->head != s->tail) {
		uint16_t h = s->queue[s->tail % MIDI_QUEUE_WORDS];
		unsigned int n = h & 0xFFu;

		if (pos + n > MIDI_LANE_WORDS)
			break;
		for (unsigned int i = 0; i < n; i++)
			lane[pos + i] = s->queue[(s->tail + 1 + i) % MIDI_QUEUE_WORDS];
		last = pos + (h >> 8);
		pos += n;
		s->tail += n + 1;
	}
	if (pos)
		lane[last] |= 0x8000u;
	else
		lane[0] = MIDI_LANE_EMPTY;
}

void midi_voices_off_frame(uint16_t frame[MIDI_FRAME_WORDS]) {
	unsigned int n = 0;

	memset(frame, 0, MIDI_FRAME_WORDS * sizeof(frame[0]));
	for (unsigned int k = 0; k <= 38; k++, n += 2)
		frame[n] = (uint16_t)(0x2000u + 4 * k);
	frame[n] = 0xA0A0u; /* as the stock: 0x209C is not among them */
	frame[2 * MIDI_LANE_WORDS] = MIDI_LANE_EMPTY;
	frame[3 * MIDI_LANE_WORDS] = MIDI_LANE_EMPTY;
}

/* --- Voices ---------------------------------------------------------------------------------- */

static unsigned int level(const struct midi_synth *s, const struct midi_voice *v) {
	const struct midi_channel *c = &s->channels[v->ch];
	unsigned int vol = (unsigned int)c->volume * c->expression / 127 * s->master / 127;

	return level_curve[((unsigned int)v->vel * vol + 126) / 127];
}

static uint8_t voice_pan(const struct midi_synth *s, const struct midi_voice *v) {
	return v->drum ? drum_pan(v->key) : s->channels[v->ch].pan;
}

/* The pitch of key with the channel's bend: fnum and octave (fact 9). */
static void pitch(const struct midi_synth *s, const struct midi_voice *v, uint8_t key,
        uint16_t *fnum, uint16_t *oct) {
	const struct midi_channel *c = &s->channels[v->ch];
	int32_t p = (int32_t)key * 256;

	if (!v->drum) {
		int32_t range = (int32_t)c->range * 256 + (int32_t)c->range_cents * 256 / 100;

		p += ((int32_t)c->bend - 8192) * range / 8192;
	}
	if (p < 0)
		p = 0;
	if (p > 127 * 256 + 255)
		p = 127 * 256 + 255;
	unsigned int note = (unsigned int)p >> 8, frac = (unsigned int)p & 0xFF, k = note % 12;

	*oct = note < 12 ? 0 : (uint16_t)(note / 12 - 1);
	*fnum = (uint16_t)(fnum_table[k] + ((fnum_table[k + 1] - fnum_table[k]) * frac + 128) / 256);
}

static uint16_t mod_word(const struct midi_synth *s, const struct midi_voice *v) {
	uint16_t m = s->channels[v->ch].mod;

	switch (zone_type(s, v->zone)) {
		case 1:
			return (uint16_t)(m | m << 4);
		case 3:
			return m;
		default:
			return (uint16_t)((m & 7u) << 4 | zword(s, v->zone, 6) >> 13);
	}
}

static void pitch_words(const struct midi_synth *s, const struct midi_voice *v, unsigned int n,
        uint16_t w[4]) {
	uint16_t fnum, oct, z2 = zword(s, v->zone, 2);

	pitch(s, v, v->key, &fnum, &oct);
	w[0] = (uint16_t)(0x1800u | n);
	w[1] = (uint16_t)(fnum << 6 | (oct & 0xFu) << 2);
	w[2] = (uint16_t)(z2 >> 12 | (zone_type(s, v->zone) < 2 ? (z2 & 0xF0u) : 0x10u));
	w[3] = mod_word(s, v);
}

static unsigned int voice_index(const struct midi_synth *s, const struct midi_voice *v) {
	return (unsigned int)(v - s->voices);
}

static void key_on(struct midi_synth *s, struct midi_voice *v, uint8_t play_key) {
	unsigned int n = voice_index(s, v);
	uint16_t z1 = zword(s, v->zone, 1), z2 = zword(s, v->zone, 2), fnum, oct, w[13];
	unsigned int type = z1 >> 13;

	pitch(s, v, play_key, &fnum, &oct);
	w[0] = (uint16_t)(0x0800u | (z1 & 0xFu) << 7 | n);
	w[1] = (uint16_t)(level(s, v) << 8 | (z1 & 0xE000u) |
	                  (type < 2 ? ((z2 & 0xFFu) >> 4 | (z2 >> 8 & 0xF0u)) : ((z2 >> 8 & 0xF0u) | 1u)));
	w[2] = (uint16_t)(fnum << 6 | (oct & 0xFu) << 2 | (z1 & 0x3Fu) >> 4);
	w[3] = (uint16_t)(z2 & (type < 2 ? 0x0F0Fu : 0x0FFFu));
	for (unsigned int i = 3; i <= 6; i++)
		w[i + 1] = zword(s, v->zone, i);
	w[8] = voice_pan(s, v) & 0x7Fu;
	if (v->drum) {
		push(s, w, 9, 0);
		return;
	}
	pitch_words(s, v, n, &w[9]);
	push(s, w, 13, 9);
}

static void key_off(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w = (uint16_t)voice_index(s, v);

	push(s, &w, 1, 0);
	v->on = false;
	v->held = false;
	v->stamp = ++s->clock;
}

static void volume_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t z1 = zword(s, v->zone, 1);
	uint16_t w[2] = {(uint16_t)(0x1000u | voice_index(s, v)),
	        (uint16_t)(level(s, v) << 8 | (z1 & 0xE000u) | 1u)};

	push(s, w, 2, 0);
}

static void pan_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w[2] = {(uint16_t)(0x2800u | voice_index(s, v)),
	        (uint16_t)((zword(s, v->zone, 1) >> 13) << 8 | voice_pan(s, v))};

	push(s, w, 2, 0);
}

static void pitch_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w[4];

	pitch_words(s, v, voice_index(s, v), w);
	push(s, w, 4, 0);
}

/* The voice that last played the channel's key, else the one free longest, else the one keyed on
 * first. */
static struct midi_voice *allocate(struct midi_synth *s, uint8_t ch, uint8_t key, bool drum) {
	struct midi_voice *free_v = NULL, *busy = NULL;

	for (unsigned int i = 0; i < MIDI_VOICES; i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->used && v->ch == ch && v->drum == drum &&
		        (drum ? drum_group(v->key) == drum_group(key) : v->key == key))
			return v;
		if (!v->on && (!free_v || v->stamp < free_v->stamp))
			free_v = v;
		if (v->on && (!busy || v->stamp < busy->stamp))
			busy = v;
	}
	return free_v ? free_v : busy;
}

static void note_off(struct midi_synth *s, uint8_t ch, uint8_t key) {
	for (unsigned int i = 0; i < MIDI_VOICES; i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->on && !v->drum && v->ch == ch && v->key == key) {
			if (s->channels[ch].sustain)
				v->held = true;
			else
				key_off(s, v);
		}
	}
}

static void note_on(struct midi_synth *s, uint8_t ch, uint8_t key, uint8_t vel) {
	const struct midi_channel *c = &s->channels[ch];
	uint8_t play_key = key;
	uint16_t zone = c->drum ? drum_zone(s, key) : melodic_zone(s, c->program, key);

	if (!zone)
		return;
	if (c->drum)
		play_key = zword(s, zone, 0) & 0x7Fu;
	struct midi_voice *v = allocate(s, ch, key, c->drum);

	v->ch = ch;
	v->key = key;
	v->vel = vel;
	v->drum = c->drum;
	v->zone = zone;
	v->used = true;
	v->held = false;
	v->stamp = ++s->clock;
	/* Drums are one-shots: no key-off, so the voice counts as free at once. */
	v->on = !c->drum;
	key_on(s, v, play_key);
}

/* --- Channel messages ------------------------------------------------------------------------ */

static void channel_reset(struct midi_channel *c, unsigned int ch) {
	memset(c, 0, sizeof(*c));
	c->volume = 100;
	c->expression = 127;
	c->pan = 64;
	c->mod = MOD_START;
	c->bank_msb = 0x79;
	c->rpn_msb = c->rpn_lsb = RPN_NONE;
	c->range = 2;
	c->bend = 8192;
	c->drum = ch == DRUM_CHANNEL;
}

typedef void (*voice_fn)(struct midi_synth *s, struct midi_voice *v);

static void each_voice(struct midi_synth *s, uint8_t ch, bool melodic_only, voice_fn fn) {
	if (s->silent)
		return;
	for (unsigned int i = 0; i < MIDI_VOICES; i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->on && v->ch == ch && !(melodic_only && v->drum))
			fn(s, v);
	}
}

/* Below 26 the modulation is off, as at the start (MOD_START). */
static uint8_t mod_level(uint8_t value) {
	return value < 26 ? MOD_START : value < 51 ? 1 : value < 76 ? 2 : value < 101 ? 3 : 4;
}

static void controller(struct midi_synth *s, uint8_t ch, uint8_t cc, uint8_t value) {
	struct midi_channel *c = &s->channels[ch];

	switch (cc) {
		case 0:
			c->bank_msb = value;
			if (value == 120 || value == 121)
				c->drum = value == 120;
			break;
		case 1: {
			uint8_t m = mod_level(value);

			/* The stock sends no update when the modulation goes off. */
			if (m != c->mod) {
				c->mod = m;
				if (m != MOD_START)
					each_voice(s, ch, true, pitch_record);
			}
			break;
		}
		case 6:
			if (c->rpn_msb == 0 && c->rpn_lsb == 0)
				c->range = value;
			break;
		case 38:
			if (c->rpn_msb == 0 && c->rpn_lsb == 0)
				c->range_cents = value;
			break;
		case 7:
			c->volume = value;
			each_voice(s, ch, false, volume_record);
			break;
		case 10:
			c->pan = value;
			each_voice(s, ch, true, pan_record);
			break;
		case 11:
			c->expression = value;
			each_voice(s, ch, false, volume_record);
			break;
		case 64:
			c->sustain = value >= 64;
			if (!c->sustain) {
				for (unsigned int i = 0; i < MIDI_VOICES; i++)
					if (s->voices[i].held && s->voices[i].ch == ch)
						key_off(s, &s->voices[i]);
				break;
			}
			/* Damp records for the channel's idle voices, piano programs only (fact 15). */
			if (!c->drum && c->program <= 8 && !s->silent)
				for (unsigned int i = 0; i < MIDI_VOICES; i++) {
					struct midi_voice *v = &s->voices[i];

					if (!v->on && v->ch == ch) {
						uint16_t w = (uint16_t)(0x2000u | i);

						push(s, &w, 1, 0);
					}
				}
			break;
		case 98:
		case 99:
			c->rpn_msb = c->rpn_lsb = RPN_NONE;
			break;
		case 100:
			c->rpn_lsb = value;
			break;
		case 101:
			c->rpn_msb = value;
			break;
		case 120:
		case 123:
			each_voice(s, ch, false, key_off);
			break;
		case 121:
			c->expression = 127;
			c->bend = 8192;
			c->mod = MOD_START;
			c->rpn_msb = c->rpn_lsb = RPN_NONE;
			each_voice(s, ch, false, volume_record);
			each_voice(s, ch, true, pitch_record);
			break;
		default:
			break;
	}
}

void midi_synth_event(struct midi_synth *s, const struct midi_event *ev) {
	if (ev->kind != MIDI_EV_CHANNEL)
		return;
	uint8_t ch = ev->status & 0x0F;

	switch (ev->status & 0xF0) {
		case 0x80:
			note_off(s, ch, ev->d1);
			break;
		case 0x90:
			if (ev->d2 == 0)
				note_off(s, ch, ev->d1);
			else if (!s->silent)
				note_on(s, ch, ev->d1, ev->d2);
			break;
		case 0xB0:
			controller(s, ch, ev->d1, ev->d2);
			break;
		case 0xC0:
			s->channels[ch].program = ev->d1;
			break;
		case 0xE0:
			s->channels[ch].bend = (uint16_t)(ev->d1 | ev->d2 << 7);
			each_voice(s, ch, true, pitch_record);
			break;
		default:
			break;
	}
}

void midi_synth_set_master(struct midi_synth *s, uint8_t master) {
	s->master = master > 127 ? 127 : master;
	for (uint8_t ch = 0; ch < 16; ch++)
		each_voice(s, ch, false, volume_record);
}

void midi_synth_notes_off(struct midi_synth *s) {
	for (unsigned int i = 0; i < MIDI_VOICES; i++)
		if (s->voices[i].on)
			key_off(s, &s->voices[i]);
}

void midi_synth_reset(struct midi_synth *s) {
	memset(s->voices, 0, sizeof(s->voices));
	for (unsigned int ch = 0; ch < 16; ch++)
		channel_reset(&s->channels[ch], ch);
	s->clock = 0;
	s->silent = false;
	s->head = s->tail = 0;
}

void midi_synth_init(struct midi_synth *s, const struct midi_bank *bank) {
	memset(s, 0, sizeof(*s));
	s->bank = *bank;
	s->master = 127;
	midi_synth_reset(s);
}
