/* SPDX-License-Identifier: MIT */
/*
 * MIDI events to the DSP synth's records (doc/hw/dsp-midi.md facts 7-15): voice allocation,
 * zones, pitch and level. The records are queued in groups (a melodic note-on is a key-on and
 * its pitch, which stay in one lane) and taken out one lane per 5 ms slot.
 *
 * The SGOLD 0602 synth (MIDI_BANK_0602, doc/hw/sgold-s66-dsp.md "Stock MIDI") takes the same
 * bank layout with a 0x600-word index, 40 voices and records of its own: an 8-word key-on that
 * carries the pitch, no pan, and a different bend computation.
 */
#include <string.h>

#include "pcm.h"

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

static bool is_0602(const struct midi_synth *s) {
	return s->bank.kind == MIDI_BANK_0602;
}

static unsigned int n_voices(const struct midi_synth *s) {
	return is_0602(s) ? MIDI_VOICES_0602 : MIDI_VOICES;
}

static size_t index_words(const struct midi_synth *s) {
	return is_0602(s) ? MIDI_BANK_INDEX_0602 : MIDI_BANK_INDEX;
}

uint16_t midi_lane_empty(const struct midi_bank *bank) {
	return bank->kind == MIDI_BANK_0602 ? MIDI_LANE_EMPTY_0602 : MIDI_LANE_EMPTY;
}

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
	return i < index_words(s) && i < s->bank.words ? s->bank.table[i] : 0;
}

static bool zone_ok(const struct midi_synth *s, uint16_t zone) {
	return zone >= index_words(s) && zone + MIDI_ZONE_WORDS <= s->bank.words;
}

static unsigned int zone_type(const struct midi_synth *s, uint16_t zone) {
	return zword(s, zone, 1) >> 13;
}

/* The melodic zone for program and key (fact 13), 0 if there's none. The 0602's stock searches
 * all six slots (S66 A13B050C). */
static uint16_t melodic_zone(const struct midi_synth *s, unsigned int program, unsigned int key) {
	uint16_t zone = 0;
	const unsigned int slots = is_0602(s) ? 6 : ZONE_SLOTS;
	const unsigned int threshold = is_0602(s) ? MIDI_ALT_THRESHOLD_0602 : MIDI_ALT_THRESHOLD;

	for (unsigned int i = 0; i < slots; i++) {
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
	        ((z6 & 7u) | ((z2 >> 1) & 0x78u)) >= threshold) {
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

/* Keys that cut each other share a voice (fact 14; the 0602's stock adds the whistles 71/72,
 * S66 A13B09EC). */
static uint8_t drum_group(const struct midi_synth *s, uint8_t key) {
	switch (key) {
		case 72:
			return is_0602(s) ? 71 : key;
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
		lane[0] = midi_lane_empty(&s->bank);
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

	if (v->ch != MIDI_TONE_CHANNEL)
		vol = vol * s->song_master / 127;
	return level_curve[((unsigned int)v->vel * vol + 126) / 127];
}

static uint8_t voice_pan(const struct midi_synth *s, const struct midi_voice *v) {
	const struct midi_channel *c = &s->channels[v->ch];
	const unsigned int drum = v->key - MIDI_DRUM_PAN_KEY;

	if (v->drum && !c->pan_set)
		return s->bank.drum_pans && drum < MIDI_DRUM_PANS ? s->bank.drum_pans[drum] : 64;
	return c->pan;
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

/* A bipolar triangle, peak 128. The phase wraps at one cycle. */
static int triangle(uint32_t phase) {
	int x = (int)(phase >> 23);

	return x < 256 ? x - 128 : 383 - x;
}

static int16_t mix(int sample) {
	return sample > 32767 ? 32767 : sample < -32768 ? -32768 : (int16_t)sample;
}

/* The DSP's instrument ROM isn't available to a PCM sink. Use the same voices and
 * controllers with simple oscillators, a short attack/release and decaying drums. */
void midi_pcm_slot(const struct midi_synth *s, struct midi_pcm *pcm, unsigned rate,
        int16_t *out, unsigned count) {
	memset(out, 0, count * 2 * sizeof(*out));
	for (unsigned i = 0; i < n_voices(s); i++) {
		const struct midi_voice *v = &s->voices[i];
		struct midi_osc *o = &pcm->osc[i];

		if (!v->used)
			continue;
		if (o->stamp != v->stamp && (v->on || v->drum))
			*o = (struct midi_osc){.stamp = v->stamp, .noise = v->stamp,
			        .program = s->channels[v->ch].program};
		int target = v->on || v->drum ? (int)level(s, v) : 0;
		target *= target;
		if (v->drum)
			target = o->age < 32 ? target * (32 - (int)o->age) / 32 : 0;
		else if (o->program < 16 || (o->program >= 24 && o->program < 40))
			target = target * 64 / (64 + (int)(o->age >> 1));
		if (!target && !o->amplitude)
			continue;
		uint16_t fnum, oct;

		pitch(s, v, v->key, &fnum, &oct);
		/* A4 is fnum 580, octave 4. Phase increment in turns, Q32. */
		uint32_t step = (uint32_t)(((uint64_t)fnum * 440 << (28 + oct)) / (580 * rate));
		int pan = voice_pan(s, v);
		int amp = o->amplitude << 8;
		int delta = (target * 256 - amp) / (int)count;
		unsigned harmonic = 2 + (o->program / 8) % 3;
		bool bright = o->program < 64 && step < 0x80000000u / harmonic;

		for (unsigned j = 0; j < count; j++) {
			int wave = triangle(o->phase);

			if (v->drum && v->key > 36) {
				o->noise = o->noise * 1664525u + 1013904223u;
				wave = (int)(o->noise >> 24) - 128;
			} else if (bright)
				wave += triangle(o->phase * harmonic) / 3;
			o->phase += step;
			amp += delta;
			int sample = wave * (amp >> 8);
			out[2 * j] = mix(out[2 * j] + ((sample * (127 - pan)) >> 10));
			out[2 * j + 1] = mix(out[2 * j + 1] + ((sample * pan) >> 10));
		}
		o->amplitude = target;
		o->age++;
	}
}

/* round(1000 * 2^(m / 1000)) for m in 0-999: e^x by its series in Q30, x = m ln 2 / 1000. */
static uint32_t pow2_milli(uint32_t m) {
	const uint64_t one = 1ull << 30, ln2 = 744261118ull; /* ln 2 in Q30 */
	uint64_t x = ln2 * m / 1000, term = one, sum = one;

	for (unsigned int n = 1; n < 12 && term; n++) {
		term = term * x / one / n;
		sum += term;
	}
	return (uint32_t)((sum * 1000 + one / 2) >> 30);
}

/* The 0602 stock's bend (S66 A13B03A8): the ratio in thousandths, then the octave folded until
 * fnum lies between the table's ends. The key-on itself carries the unbent pitch. */
static void pitch_0602(const struct midi_synth *s, const struct midi_voice *v, uint8_t key,
        uint16_t *fnum, uint16_t *oct) {
	const struct midi_channel *c = &s->channels[v->ch];
	int32_t bend = v->drum ? 0 : (int32_t)c->bend - 8192;
	uint32_t f = fnum_table[key % 12], o = key < 12 ? 0 : key / 12u - 1;

	if (bend == 0) {
		*fnum = (uint16_t)f;
		*oct = (uint16_t)o;
		return;
	}
	uint32_t x = (uint32_t)(bend < 0 ? -bend : bend) * 1000u;
	uint32_t cents = (c->range * ((x + 0x1000u) >> 13) + 6) / 12; /* thousandths of an octave */
	uint32_t ratio = (1u << (cents / 1000 > 20 ? 20 : cents / 1000)) * pow2_milli(cents % 1000);
	uint64_t u;

	if (bend < 0) {
		u = (uint64_t)f * 1000000u / ratio;
		for (; u < fnum_table[0] * 1000u; u <<= 1)
			if (o)
				o--;
	} else {
		u = (uint64_t)ratio * f;
		for (; u > fnum_table[12] * 1000u; u = (u + 1) >> 1)
			if (o < 7)
				o++;
	}
	*fnum = (uint16_t)((u + 500) / 1000);
	*oct = (uint16_t)o;
}

static uint16_t mod_word(const struct midi_synth *s, const struct midi_voice *v) {
	uint16_t m = s->channels[v->ch].mod;
	/* The 0602's stock keeps the whole byte, 0xFF (off) included (S66 A13B0350). */
	uint16_t low = is_0602(s) ? m : (m & 7u);

	switch (zone_type(s, v->zone)) {
		case 1:
			return (uint16_t)(m | m << 4);
		case 3:
			return m;
		default:
			return (uint16_t)(low << 4 | zword(s, v->zone, 6) >> 13);
	}
}

static unsigned int voice_index(const struct midi_synth *s, const struct midi_voice *v) {
	return (unsigned int)(v - s->voices);
}

/* 0602 sub-commands: (voice << 2) | 1 under an operation in bits 15-10 (S66 A13B075C etc.). */
static uint16_t op_0602(const struct midi_synth *s, const struct midi_voice *v, uint16_t op) {
	return (uint16_t)(op | (voice_index(s, v) & 0x3Fu) << 2 | 1u);
}

static void pitch_words(const struct midi_synth *s, const struct midi_voice *v, unsigned int n,
        uint16_t w[4]) {
	uint16_t fnum, oct, z2 = zword(s, v->zone, 2);

	if (is_0602(s)) {
		/* Word 7 is the next zone's first: the stock reads it too (S66 A13B05A8). */
		uint16_t z1 = zword(s, v->zone, 1), z7 = zword(s, v->zone, 7);

		pitch_0602(s, v, v->play, &fnum, &oct);
		w[0] = op_0602(s, v, 0x3400u);
		w[1] = (uint16_t)(fnum << 6 | (oct & 0xFu) << 2 | (z1 >> 4 & 3u));
		w[2] = (uint16_t)((z2 & 0xF0u) | z2 >> 12 | (z7 >> 4 & 0xF00u) | (z7 & 0xF0u) << 8);
		w[3] = mod_word(s, v);
		return;
	}
	pitch(s, v, v->key, &fnum, &oct);
	w[0] = (uint16_t)(0x1800u | n);
	w[1] = (uint16_t)(fnum << 6 | (oct & 0xFu) << 2);
	w[2] = (uint16_t)(z2 >> 12 | (zone_type(s, v->zone) < 2 ? (z2 & 0xF0u) : 0x10u));
	w[3] = mod_word(s, v);
}

/* The 0602 key-on: the zone's words 1-6, its level and the unbent pitch of the key it plays.
 * A note started under a bend gets a pitch record as well (the stock leaves it unbent until the
 * next bend). */
static void key_on_0602(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w[12], fnum = fnum_table[v->play % 12], oct = v->play < 12 ? 0 : v->play / 12u - 1;

	w[0] = op_0602(s, v, 0x1400u);
	w[1] = (uint16_t)(zword(s, v->zone, 1) | (level(s, v) << 8 & 0x1F00u));
	w[2] = (uint16_t)(fnum << 6 | (oct << 2 & 0x3Cu));
	for (unsigned int i = 2; i <= 6; i++)
		w[i + 1] = zword(s, v->zone, i);
	/* The stock turns the channel's modulation off at each key-on (S66 A13B075C). */
	s->channels[v->ch].mod = MOD_START;
	if (v->drum || s->channels[v->ch].bend == 8192) {
		push(s, w, 8, 0);
		return;
	}
	pitch_words(s, v, voice_index(s, v), &w[8]);
	push(s, w, 12, 8);
}

static void key_on(struct midi_synth *s, struct midi_voice *v, uint8_t play_key) {
	unsigned int n = voice_index(s, v);
	uint16_t z1 = zword(s, v->zone, 1), z2 = zword(s, v->zone, 2), fnum, oct, w[13];
	unsigned int type = z1 >> 13;

	v->play = play_key;
	if (is_0602(s)) {
		key_on_0602(s, v);
		return;
	}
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

static void release(struct midi_synth *s, struct midi_voice *v) {
	v->on = false;
	v->held = false;
	v->stamp = ++s->clock;
}

static void key_off(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w = is_0602(s) ? op_0602(s, v, 0x0400u) : (uint16_t)voice_index(s, v);

	/* The 0602's drums take no key-off: the voice is only freed (S66 A13B0D60). */
	if (!(is_0602(s) && v->drum))
		push(s, &w, 1, 0);
	release(s, v);
}

static void damp_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w = is_0602(s) ? op_0602(s, v, 0x4400u) : (uint16_t)(0x2000u | voice_index(s, v));

	push(s, &w, 1, 0);
}

static void volume_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t z1 = zword(s, v->zone, 1);
	uint16_t w[2] = {is_0602(s) ? op_0602(s, v, 0x2400u) : (uint16_t)(0x1000u | voice_index(s, v)),
	        (uint16_t)((level(s, v) & 0x1Fu) << 8 | (z1 & 0xE000u) | 1u)};

	push(s, w, 2, 0);
}

static void pan_record(struct midi_synth *s, struct midi_voice *v) {
	/* The 0602 synth is mono: its stock ignores CC10. */
	if (is_0602(s))
		return;
	uint16_t w[2] = {(uint16_t)(0x2800u | voice_index(s, v)),
	        (uint16_t)((zword(s, v->zone, 1) >> 13) << 8 | voice_pan(s, v))};

	push(s, w, 2, 0);
}

static void pitch_record(struct midi_synth *s, struct midi_voice *v) {
	uint16_t w[4];

	pitch_words(s, v, voice_index(s, v), w);
	push(s, w, 4, 0);
}

/* The 0602's All Sound Off: a key-on at level 0, then the voice is free (S66 A13B1434, CC120). */
static void silence_0602(struct midi_synth *s, struct midi_voice *v) {
	uint8_t vel = v->vel;

	v->vel = 0;
	key_on(s, v, v->play);
	v->vel = vel;
	release(s, v);
}

/* The voice that last played the channel's key, else the one free longest, else the one keyed on
 * first. */
static struct midi_voice *allocate(struct midi_synth *s, uint8_t ch, uint8_t key, bool drum) {
	struct midi_voice *free_v = NULL, *busy = NULL;

	for (unsigned int i = 0; i < n_voices(s); i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->used && v->ch == ch && v->drum == drum &&
		        (drum ? drum_group(s, v->key) == drum_group(s, key) : v->key == key))
			return v;
		if (!v->on && (!free_v || v->stamp < free_v->stamp))
			free_v = v;
		if (v->on && (!busy || v->stamp < busy->stamp))
			busy = v;
	}
	return free_v ? free_v : busy;
}

static void note_off(struct midi_synth *s, uint8_t ch, uint8_t key) {
	for (unsigned int i = 0; i < n_voices(s); i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->on && v->ch == ch && v->key == key) {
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
		play_key = zword(s, zone, 0) & (is_0602(s) ? 0xFFu : 0x7Fu);
	struct midi_voice *v = allocate(s, ch, key, c->drum);

	v->ch = ch;
	v->key = key;
	v->vel = vel;
	v->drum = c->drum;
	v->zone = zone;
	v->used = true;
	v->held = false;
	v->stamp = ++s->clock;
	/* Drums are one-shots: no key-off. On the 0801 the voice counts as free at once; the 0602's
	 * stock frees it at the note-off. */
	v->on = !c->drum || is_0602(s);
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
	for (unsigned int i = 0; i < n_voices(s); i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->on && v->ch == ch && !(melodic_only && v->drum))
			fn(s, v);
	}
}

/* Below 26 the modulation is off, as at the start (MOD_START); the 0602's stock sends level 0
 * instead (S66 A13B11E0). */
static uint8_t mod_level(const struct midi_synth *s, uint8_t value) {
	if (value < 26)
		return is_0602(s) ? 0 : MOD_START;
	return value < 51 ? 1 : value < 76 ? 2 : value < 101 ? 3 : 4;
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
			uint8_t m = mod_level(s, value);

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
			c->pan_set = true;
			each_voice(s, ch, true, pan_record);
			break;
		case 11:
			c->expression = value;
			each_voice(s, ch, false, volume_record);
			break;
		case 64:
			c->sustain = value >= 64;
			if (!c->sustain) {
				for (unsigned int i = 0; i < n_voices(s); i++)
					if (s->voices[i].held && s->voices[i].ch == ch)
						key_off(s, &s->voices[i]);
				break;
			}
			/* Damp records for the channel's idle voices, piano programs only (fact 15). */
			if (!c->drum && c->program <= 8 && !s->silent)
				for (unsigned int i = 0; i < n_voices(s); i++) {
					struct midi_voice *v = &s->voices[i];

					if (!v->on && v->ch == ch)
						damp_record(s, v);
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
			each_voice(s, ch, false, is_0602(s) ? silence_0602 : key_off);
			break;
		case 123:
			each_voice(s, ch, false, key_off);
			break;
		case 121:
			c->expression = 127;
			c->bend = 8192;
			c->mod = MOD_START;
			c->rpn_msb = c->rpn_lsb = RPN_NONE;
			/* The 0602's stock only resets: its records follow the next events. */
			if (is_0602(s))
				break;
			each_voice(s, ch, false, volume_record);
			each_voice(s, ch, true, pitch_record);
			break;
		default:
			break;
	}
}

static void all_volumes(struct midi_synth *s) {
	for (uint8_t ch = 0; ch <= MIDI_TONE_CHANNEL; ch++)
		each_voice(s, ch, false, volume_record);
}

/* SP-MIDI's table: pairs of a channel and the voices the song needs with it and the ones before.
 * Channels beyond the synth's voices, and those not in the table, are silent. */
static void mip_table(struct midi_synth *s, const uint8_t *pairs, unsigned int n) {
	if (n > MIDI_TONE_CHANNEL)
		return;
	for (unsigned int i = 0; i < n; i++)
		if (pairs[2 * i] >= MIDI_TONE_CHANNEL || (i && pairs[2 * i + 1] < pairs[2 * i - 1]))
			return;
	for (unsigned int ch = 0; ch < MIDI_TONE_CHANNEL; ch++)
		s->channels[ch].muted = true;
	for (unsigned int i = 0; i < n; i++)
		if (pairs[2 * i + 1] <= n_voices(s))
			s->channels[pairs[2 * i]].muted = false;
}

/* Universal realtime messages to any device: 7F, device, two identifiers, data, F7. */
static void sysex(struct midi_synth *s, const struct midi_event *ev) {
	const uint8_t *d = ev->data;

	if (ev->status != 0xF0 || ev->len < 5 || d[0] != 0x7F || d[ev->len - 1] != 0xF7)
		return;
	if (d[2] == 0x04 && d[3] == 0x01 && ev->len >= 7) {
		s->song_master = d[5] & 0x7Fu;
		all_volumes(s);
	} else if (d[2] == 0x0B && d[3] == 0x01 && ev->len % 2) {
		mip_table(s, d + 4, (unsigned int)(ev->len - 5) / 2);
	}
}

void midi_synth_event(struct midi_synth *s, const struct midi_event *ev) {
	if (ev->kind == MIDI_EV_SYSEX)
		sysex(s, ev);
	if (ev->kind != MIDI_EV_CHANNEL)
		return;
	uint8_t ch = ev->status & 0x0F;
	const bool muted = s->channels[ch].muted;

	switch (ev->status & 0xF0) {
		case 0x80:
			note_off(s, ch, ev->d1);
			break;
		case 0x90:
			if (ev->d2 == 0)
				note_off(s, ch, ev->d1);
			else if (!s->silent && !muted)
				note_on(s, ch, ev->d1, ev->d2);
			break;
		case 0xB0:
			controller(s, ch, ev->d1, ev->d2);
			break;
		case 0xC0:
			if (!muted)
				s->channels[ch].program = ev->d1;
			break;
		case 0xE0:
			s->channels[ch].bend = (uint16_t)(ev->d1 | ev->d2 << 7);
			if (!muted)
				each_voice(s, ch, true, pitch_record);
			break;
		default:
			break;
	}
}

void midi_synth_set_master(struct midi_synth *s, uint8_t master) {
	s->master = master > 127 ? 127 : master;
	all_volumes(s);
}

/* The key nearest freq and the bend (range 2) that makes up the rest. Key k sounds at
 * 440 · 2^((k - 69) / 12) Hz: compared in mHz with the semitone as 1000/12 thousandths of an
 * octave, then the remainder in cents from the ratio (1731 cents per unit of ln, near 1). */
static void tone_pitch(unsigned int freq, uint8_t *key, uint16_t *bend) {
	uint64_t want = (uint64_t)freq * 1000;
	uint64_t best_hz = 0;
	unsigned int best = 0;

	for (unsigned int k = 0; k < 128; k++) {
		int semis = (int)k - 69;
		int oct = semis >= 0 ? semis / 12 : -((-semis + 11) / 12);
		unsigned int part = (unsigned int)(semis - oct * 12);
		uint64_t hz = 440ull * pow2_milli((part * 1000 + 6) / 12);

		hz = oct >= 0 ? hz << oct : hz >> -oct;
		if (k == 0 || (hz > want ? hz - want : want - hz) < (best_hz > want ? best_hz - want :
		                                                                  want - best_hz)) {
			best = k;
			best_hz = hz;
		}
	}
	int32_t cents = (int32_t)(((int64_t)want - (int64_t)best_hz) * 1731 / (int64_t)best_hz);

	if (cents > 100)
		cents = 100;
	if (cents < -100)
		cents = -100;
	*key = (uint8_t)best;
	*bend = (uint16_t)(8192 + cents * 8192 / 200);
}

void midi_synth_tone(struct midi_synth *s, unsigned int freq, uint8_t velocity) {
	struct midi_channel *c = &s->channels[MIDI_TONE_CHANNEL];

	if (s->tone_key != 0xFF) {
		note_off(s, MIDI_TONE_CHANNEL, s->tone_key);
		s->tone_key = 0xFF;
	}
	if (!freq || !velocity)
		return;
	uint8_t key;

	tone_pitch(freq, &key, &c->bend);
	note_on(s, MIDI_TONE_CHANNEL, key, velocity > 127 ? 127 : velocity);
	s->tone_key = key;
}

void midi_synth_reset(struct midi_synth *s) {
	memset(s->voices, 0, sizeof(s->voices));
	for (unsigned int ch = 0; ch <= MIDI_TONE_CHANNEL; ch++)
		channel_reset(&s->channels[ch], ch);
	s->channels[MIDI_TONE_CHANNEL].program = MIDI_TONE_PROGRAM;
	s->tone_key = 0xFF;
	s->song_master = 127;
	s->clock = 0;
	s->silent = false;
	s->head = s->tail = 0;
}

void midi_synth_loop(struct midi_synth *s) {
	for (unsigned int i = 0; i < n_voices(s); i++) {
		struct midi_voice *v = &s->voices[i];

		if (v->ch == MIDI_TONE_CHANNEL)
			continue;
		if (v->on)
			key_off(s, v);
		memset(v, 0, sizeof(*v));
	}
	for (unsigned int ch = 0; ch < MIDI_TONE_CHANNEL; ch++)
		channel_reset(&s->channels[ch], ch);
	s->song_master = 127;
}

void midi_synth_init(struct midi_synth *s, const struct midi_bank *bank) {
	memset(s, 0, sizeof(*s));
	s->bank = *bank;
	s->master = 127;
	midi_synth_reset(s);
}
