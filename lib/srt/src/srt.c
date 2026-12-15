/* SPDX-License-Identifier: MIT */
/*
 * SRT tones (doc/hw/srt.md, the parser FUN_a06e64f8): a note is the voice count in frequency
 * words and a duration; a word from 0xFF00 on is a command, some with the next word as their
 * argument. The stock skips 0xFFF1 and 0xFFFF as frequencies and lets srt_play_note tell the
 * vibration motor from nothing; here both are notes.
 */
#include <errno.h>

#include <srt/srt.h>

#define SRT_COMMAND_FIRST 0xFF00u
#define SRT_END_LAST      0xFFFEu

static int word(const struct srt_reader *r, size_t at, uint16_t *w) {
	if (at >= r->n)
		return 0;
	*w = r->words[at];
	return 1;
}

static int done(struct srt_reader *r, struct srt_event *ev, enum srt_event_type type, uint16_t arg) {
	ev->type = type;
	ev->arg = arg;
	r->pos = r->n;
	return type == SRT_EV_BAD ? -EBADMSG : 1;
}

int srt_next(struct srt_reader *r, struct srt_event *ev) {
	uint16_t w;
	size_t at = r->pos;

	ev->voices = 0;
	ev->freq[0] = ev->freq[1] = ev->freq[2] = 0;
	ev->duration = 0;
	ev->arg = 0;
	ev->at = at;
	if (!word(r, at, &w))
		return 0;

	if (w < SRT_COMMAND_FIRST || w == SRT_VIBRA || w == SRT_NOTHING) {
		if (r->n - at < (size_t)r->voices + 1u)
			return done(r, ev, SRT_EV_BAD, w);
		ev->type = SRT_EV_NOTE;
		ev->voices = r->voices;
		for (unsigned int i = 0; i < r->voices; i++)
			ev->freq[i] = r->words[at + i];
		ev->duration = r->words[at + r->voices];
		/* The stock lets the first word decide; a command among the others ends the tone. */
		for (unsigned int i = 1; i < r->voices; i++) {
			if (ev->freq[i] >= SRT_COMMAND_FIRST)
				return done(r, ev, SRT_EV_BAD, ev->freq[i]);
		}
		r->pos = at + r->voices + 1u;
		return 1;
	}

	switch (w) {
		case SRT_TARGET:
			if (!word(r, at + 1, &w) || w < 1 || w > 3)
				return done(r, ev, SRT_EV_BAD, w);
			ev->type = SRT_EV_TARGET;
			ev->arg = w;
			r->voices = (uint8_t)w;
			r->pos = at + 2;
			return 1;
		case SRT_REPEAT:
			if (!word(r, at + 1, &w))
				return done(r, ev, SRT_EV_BAD, SRT_REPEAT);
			ev->type = SRT_EV_REPEAT;
			ev->arg = w;
			r->pos = at + 2;
			return 1;
		case SRT_BLOCK_END:
			ev->type = SRT_EV_BLOCK_END;
			r->pos = at + 1;
			return 1;
		case SRT_MARKER:
			ev->type = SRT_EV_MARKER;
			r->pos = at + 1;
			return 1;
		case SRT_JUMP_BACK:
		case SRT_JUMP_END:
			ev->type = SRT_EV_JUMP;
			ev->arg = w;
			r->pos = at + 1;
			return 1;
		default:
			if (w >= SRT_END_FIRST && w <= SRT_END_LAST)
				return done(r, ev, SRT_EV_END, w);
			return done(r, ev, SRT_EV_BAD, w);
	}
}
