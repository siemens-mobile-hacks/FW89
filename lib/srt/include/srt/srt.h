/* SPDX-License-Identifier: MIT */
/*
 * SRT tones (doc/hw/srt.md): the stock firmware's word-stream tone format, one event per call of
 * srt_next(). The stock reads the stream with a cursor and acts on the commands itself; this only
 * reports them. Not verified on a real stock stream: none is known yet.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The command words: 0xFFF1 + the code the stock's parser switches on. */
#define SRT_VIBRA       0xFFF1u /* as a note's first word: the vibration motor, not a tone */
#define SRT_NOTHING     0xFFFFu /* as a note's first word: plays nothing */
#define SRT_BLOCK_END   0xFFF5u /* the repeat block ends */
#define SRT_TARGET      0xFFF6u /* next word: 1 DSP, 2 DSP and ringer, 3 ringer */
#define SRT_REPEAT      0xFFF7u /* next word: how often; 1 is forever */
#define SRT_JUMP_BACK   0xFFF8u /* back to the marker, while repeats remain */
#define SRT_JUMP_END    0xFFF9u /* as SRT_JUMP_BACK, and the block ends at the last one */
#define SRT_MARKER      0xFFFAu /* the marker comes here */
#define SRT_END_FIRST   0xFFFBu /* SRT_END_FIRST..SRT_END_LAST end the tone */

enum srt_event_type {
	SRT_EV_NOTE,    /* voices frequencies and a duration; SRT_VIBRA and SRT_NOTHING come as a note */
	SRT_EV_TARGET,  /* arg: 1, 2 or 3 */
	SRT_EV_REPEAT,  /* arg: the count word */
	SRT_EV_BLOCK_END,
	SRT_EV_MARKER,
	SRT_EV_JUMP,    /* arg: SRT_JUMP_BACK or SRT_JUMP_END */
	SRT_EV_END,     /* arg: the word */
	SRT_EV_BAD,     /* arg: the word: a command the stock ends the tone on */
};

struct srt_event {
	enum srt_event_type type;
	uint8_t voices;    /* 1..3: how many frequency words the note had */
	uint16_t freq[3];  /* the note's frequency words; 0 for the voices it doesn't have */
	uint16_t duration; /* the note's last word */
	uint16_t arg;
	size_t at;         /* the word index the event starts at */
};

/* The cursor's state between events: the voice count a note has (1 until a target command). */
struct srt_reader {
	const uint16_t *words;
	size_t n;
	size_t pos;
	uint8_t voices;
};

static inline void srt_reader_init(struct srt_reader *r, const uint16_t *words, size_t n) {
	r->words = words;
	r->n = n;
	r->pos = 0;
	r->voices = 1;
}

/*
 * The next event into *ev: 1, 0 at the end of the stream, -EBADMSG where the stock's parser would
 * end the tone on a malformed event (a note cut short, an unknown target). After SRT_EV_END or
 * SRT_EV_BAD the stream is at its end: the next call returns 0.
 */
int srt_next(struct srt_reader *r, struct srt_event *ev);
