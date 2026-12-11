/* SPDX-License-Identifier: MIT */
/*
 * MMAPI tone sequences (ToneControl, audio/x-tone-seq) and single notes as SMF format 0, so that
 * they play through the same synth as MIDI files.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "midi/midi.h"

#define TONE_VERSION     (-2)
#define TONE_TEMPO       (-3)
#define TONE_RESOLUTION  (-4)
#define TONE_BLOCK_START (-5)
#define TONE_BLOCK_END   (-6)
#define TONE_PLAY_BLOCK  (-7)
#define TONE_SET_VOLUME  (-8)
#define TONE_REPEAT      (-9)
#define TONE_SILENCE     (-1)

#define TONE_PROGRAM 79 /* Ocarina: close to a plain tone */
#define BLOCKS       128
#define DEPTH_MAX    8

struct out {
	uint8_t *buf;
	size_t len, cap;
	uint32_t pending; /* ticks since the last event */
	int err;
};

static void put(struct out *o, const uint8_t *b, size_t n) {
	if (o->err)
		return;
	if (o->len + n > MIDI_FILE_MAX) {
		o->err = -E2BIG;
		return;
	}
	if (o->len + n > o->cap) {
		size_t cap = o->cap ? o->cap * 2 : 256;

		while (cap < o->len + n)
			cap *= 2;
		uint8_t *nb = realloc(o->buf, cap);

		if (!nb) {
			o->err = -ENOMEM;
			return;
		}
		o->buf = nb;
		o->cap = cap;
	}
	memcpy(o->buf + o->len, b, n);
	o->len += n;
}

static void event(struct out *o, const uint8_t *b, size_t n) {
	uint8_t v[5];
	unsigned int k = 0;
	uint32_t d = o->pending;

	v[4] = d & 0x7F;
	for (d >>= 7, k = 1; d && k < 5; d >>= 7, k++)
		v[4 - k] = 0x80 | (d & 0x7F);
	put(o, &v[5 - k], k);
	put(o, b, n);
	o->pending = 0;
}

static void header(struct out *o, uint16_t division, uint32_t tempo_us) {
	const uint8_t h[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, (uint8_t)(division >> 8),
	        (uint8_t)division, 'M', 'T', 'r', 'k', 0, 0, 0, 0};
	const uint8_t tempo[] = {0xFF, 0x51, 3, (uint8_t)(tempo_us >> 16), (uint8_t)(tempo_us >> 8),
	        (uint8_t)tempo_us};
	const uint8_t program[] = {0xC0, TONE_PROGRAM};

	put(o, h, sizeof(h));
	event(o, tempo, sizeof(tempo));
	event(o, program, sizeof(program));
}

static int finish(struct out *o, uint8_t **out, size_t *out_len) {
	static const uint8_t end[] = {0xFF, 0x2F, 0};

	event(o, end, sizeof(end));
	if (o->err) {
		free(o->buf);
		return o->err;
	}
	uint32_t n = (uint32_t)(o->len - 22);

	o->buf[18] = (uint8_t)(n >> 24);
	o->buf[19] = (uint8_t)(n >> 16);
	o->buf[20] = (uint8_t)(n >> 8);
	o->buf[21] = (uint8_t)n;
	*out = o->buf;
	*out_len = o->len;
	return 0;
}

static void note(struct out *o, int key, uint32_t ticks) {
	if (key >= 0) {
		const uint8_t on[] = {0x90, (uint8_t)key, 100}, off[] = {0x80, (uint8_t)key, 0};

		event(o, on, 3);
		o->pending = ticks;
		event(o, off, 3);
	} else {
		o->pending += ticks;
	}
}

struct seq {
	const int8_t *s;
	size_t n; /* pairs */
	size_t block[BLOCKS]; /* pair index after BLOCK_START, or 0 */
};

/* Plays pairs [i, end) or up to the block's end; false on an error. */
static bool play(const struct seq *q, size_t i, int block, unsigned int depth, struct out *o) {
	int repeat = 1;

	for (; i < q->n && !o->err; i++) {
		int a = q->s[2 * i], b = q->s[2 * i + 1];

		if (a == TONE_BLOCK_END) {
			if (block < 0 || b != block)
				return false;
			return true;
		}
		if (a == TONE_BLOCK_START) {
			if (block >= 0 || b < 0)
				return false;
			while (i < q->n && !(q->s[2 * i] == TONE_BLOCK_END && q->s[2 * i + 1] == b))
				i++;
			if (i == q->n)
				return false;
			continue;
		}
		if (a == TONE_PLAY_BLOCK) {
			if (b < 0 || !q->block[b] || depth >= DEPTH_MAX ||
			        !play(q, q->block[b], b, depth + 1, o))
				return false;
			continue;
		}
		if (a == TONE_SET_VOLUME) {
			const uint8_t cc[] = {0xB0, 7, (uint8_t)((b < 0 ? 0 : b > 100 ? 100 : b) * 127 / 100)};

			event(o, cc, 3);
			continue;
		}
		if (a == TONE_REPEAT) {
			if (b < 2)
				return false;
			repeat = b;
			continue;
		}
		if ((a < 0 && a != TONE_SILENCE) || b <= 0)
			return false;
		for (int r = 0; r < repeat; r++)
			note(o, a, 4u * (uint32_t)b);
		repeat = 1;
	}
	return block < 0;
}

int midi_from_tones(const uint8_t *seq, size_t len, uint8_t **out, size_t *out_len) {
	struct seq q = {.s = (const int8_t *)seq, .n = len / 2};
	struct out o = {0};
	size_t i = 0;
	int tempo = 30, resolution = 64;

	if (!seq || len < 2 || len % 2 || q.s[0] != TONE_VERSION || q.s[1] != 1)
		return -EINVAL;
	i = 1;
	if (i < q.n && q.s[2 * i] == TONE_TEMPO) {
		tempo = q.s[2 * i + 1];
		i++;
	}
	if (i < q.n && q.s[2 * i] == TONE_RESOLUTION) {
		resolution = q.s[2 * i + 1];
		i++;
	}
	if (tempo < 5 || resolution < 1)
		return -EINVAL;
	for (size_t k = i; k < q.n; k++)
		if (q.s[2 * k] == TONE_BLOCK_START && q.s[2 * k + 1] >= 0) {
			if (q.block[q.s[2 * k + 1]])
				return -EINVAL;
			q.block[q.s[2 * k + 1]] = k + 1;
		}
	/* Ticks: 4 per tone duration unit, `resolution` per quarter, so 4/resolution of a whole
	 * note per unit as MMAPI says; the beats per minute are tempo * 4. */
	header(&o, (uint16_t)resolution, (uint32_t)(60000000u / ((unsigned int)tempo * 4u)));
	if (!play(&q, i, -1, 0, &o)) {
		free(o.buf);
		return o.err ? o.err : -EINVAL;
	}
	return finish(&o, out, out_len);
}

int midi_from_note(unsigned int key, unsigned int ms, unsigned int volume, uint8_t **out,
        size_t *out_len) {
	struct out o = {0};
	const uint8_t cc[] = {0xB0, 7, (uint8_t)((volume > 100 ? 100 : volume) * 127 / 100)};

	if (key > 127 || ms == 0)
		return -EINVAL;
	/* 500 ticks per quarter at 500,000 us: a tick is a millisecond. */
	header(&o, 500, 500000);
	event(&o, cc, 3);
	note(&o, (int)key, ms);
	return finish(&o, out, out_len);
}
