/* SPDX-License-Identifier: MIT */
/*
 * SRT tones (doc/hw/srt.md): the stock firmware's word-stream tone format and its player.
 *
 * A stream is little-endian 16-bit words. A note is as many frequency words as the stream's
 * voice count (1..3) and one duration word in ms. A word from 0xFF00 on is a command; the
 * stock's parser reads a command like a note (the words up to the duration word are consumed)
 * and follows the commands itself until a note or an end comes out: one call of srt_next() is
 * one event. The player (srt_player) keeps the stock's timing and output sequence and reaches
 * the hardware only through the callbacks of struct srt_out, so it runs on the host with a
 * driven clock.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The command words: 0xFFF1 + the code the stock's parser switches on. */
#define SRT_VIBRA      0xFFF1u /* a note's first word: the vibration motor, not a tone */
#define SRT_NOTHING    0xFFFFu /* a note's first word: silence for the duration */
#define SRT_DROP_LOOP  0xFFF5u /* the repeat block in progress is given up */
#define SRT_VOICES     0xFFF6u /* next word: 1, 2 or 3 frequency words per note */
#define SRT_REPEAT     0xFFF7u /* next word n: the block plays n times in all, then the stream goes on */
#define SRT_LOOP       0xFFF8u /* back to the marker, until the tone is stopped */
#define SRT_REPEAT_END 0xFFF9u /* as SRT_REPEAT, and the tone ends after the last pass */
#define SRT_MARKER     0xFFFAu /* the marker comes here */
#define SRT_END_FIRST  0xFFFBu /* SRT_END_FIRST..SRT_END_LAST end the tone */
#define SRT_END_LAST   0xFFFEu

#define SRT_FREQ_LIMIT 4000u /* Hz: from here on the stock refuses a note (fact 18) */

enum srt_event_type {
	SRT_EV_NOTE, /* freq[] and duration; SRT_VIBRA and SRT_NOTHING included */
	SRT_EV_END,  /* the stream ended normally: its end, 0xFFFB..0xFFFE, or a spent SRT_REPEAT_END */
	SRT_EV_BAD,  /* arg: the word the stock ends the tone on (a cut note, an unknown command) */
};

enum srt_note_kind {
	SRT_NOTE_TONE,
	SRT_NOTE_VIBRA,
	SRT_NOTE_PAUSE,
};

struct srt_event {
	enum srt_event_type type;
	enum srt_note_kind kind;
	uint8_t voices;    /* 1..3: how many frequency words the note had */
	uint16_t freq[3];  /* the note's frequency words, Hz; 0 for the voices it doesn't have */
	uint16_t duration; /* ms */
	uint16_t arg;      /* SRT_EV_BAD: the offending word */
	size_t at;         /* the word index the event starts at */
};

/* The cursor's state between events (the stock's channel record, facts 1-9). */
struct srt_reader {
	const uint8_t *words; /* 2 * n bytes, little-endian */
	size_t n;
	size_t pos;
	size_t marker;   /* SRT_MARKER's place: the index after its words; (size_t)-1: none */
	int32_t repeats; /* passes of the block still to count; -1: no block in progress */
	uint8_t voices;
	uint32_t loops; /* how often SRT_LOOP went back */
	uint32_t commands; /* followed so far */
	bool ended; /* an end was reported; the next call returns 0 */
};

static inline void srt_reader_init(struct srt_reader *r, const uint8_t *words, size_t n) {
	r->words = words;
	r->n = n;
	r->pos = 0;
	r->marker = (size_t)-1;
	r->repeats = -1;
	r->voices = 1;
	r->loops = 0;
	r->commands = 0;
	r->ended = false;
}

/* The next event into *ev: 1, 0 when the stream is at its end (after an end was reported). */
int srt_next(struct srt_reader *r, struct srt_event *ev);

/*
 * A stored tone as the stock keeps it (fact S1): the four bytes `SRTF`, a 16-bit zero, a 16-bit
 * byte length, then the words. *words points into data and *n is the length in words; -EBADMSG
 * when it is not a tone or does not fit in size. The words are not checked.
 */
int srt_record_at(const uint8_t *data, size_t size, size_t at, const uint8_t **words, size_t *n);
/* The same for a tone in a file of its own (fact S7): such a record, or the four bytes `SRTF` and
 * the words up to the file's end. */
int srt_file(const uint8_t *data, size_t size, const uint8_t **words, size_t *n);
/* The `count` tones of a table (fact S2): SRT records back to back from the start of data;
 * -EBADMSG when fewer than min_count are there. */
int srt_table(const uint8_t *data, size_t size, size_t min_count, size_t *count);

/* --- The player ------------------------------------------------------------------------------ */

enum srt_target {
	SRT_TARGET_DSP = 1,    /* the DSP's synthesizer only */
	SRT_TARGET_MIXED = 2,  /* the synthesizer and the ringer */
	SRT_TARGET_RINGER = 3, /* the ringer only */
};

enum srt_end {
	SRT_END_DONE = 0, /* the stream ended normally */
	SRT_END_FAILED,   /* a malformed stream, or a note the stock refuses */
	SRT_END_STOPPED,  /* srt_player_stop() */
};

/*
 * The hardware, in the order the stock calls it (facts 13-22). Each returns 0 or a negative
 * errno; the ringer is on while its note is not 0.
 */
struct srt_out {
	/* PMIC registers as the stock reads them at every note: 0x40 AMPLIFIER_GAIN_0 and 0x42
	 * MONO_CONTROL. A negative result: unknown (the player then writes as the stock does for
	 * an unknown state). */
	int (*gain_get)(void *ctx, uint8_t *gain);
	int (*mono_get)(void *ctx, uint8_t *mono);
	int (*gain_set)(void *ctx, uint8_t gain);
	int (*mono_set)(void *ctx, uint8_t mono);
	int (*ringer)(void *ctx, unsigned int hz); /* 0: off */
	int (*vibra)(void *ctx, uint32_t ms); /* strength 100, zero duration stops */
	/* The DSP's tone generator (fact 20): nine words for command 43 with the count -9; zeros for
	 * the voices end the note. NULL or a negative result: no DSP sound (the rest plays). */
	int (*dsp)(void *ctx, const int16_t block[9]);
	/* Called when the tone has ended; elapsed is the sum of the note durations in ms. */
	void (*ended)(void *ctx, enum srt_end end, uint32_t elapsed_ms);
};

/*
 * The route (fact 11): the target; for the DSP the two words of its block and the rate its
 * generator runs at, all three from the routing script, and the tone's volume; for the ringer the
 * gain code it ends at, the PMIC's: the smaller, the louder. With `rise` the ringer starts quietly
 * and reaches that gain in SRT_RISE_STEPS steps at most, else it starts there.
 */
struct srt_route {
	enum srt_target target;
	int16_t dsp_param[2];
	uint16_t dsp_rate;  /* Hz; 0: 8000 */
	uint8_t dsp_volume; /* 0 to 100 */
	uint8_t gain;
	bool rise;
};

/* The DSP block for a note of up to three voices (fact 20). */
void srt_dsp_block(const struct srt_route *route, const uint16_t freq[3], int16_t block[9]);

#define SRT_GAIN_FULL  0x39u /* the gain the stock writes before a ringer note */
#define SRT_MONO_RING  0x04u /* and MONO_CONTROL */
#define SRT_RISE_MS    97u   /* the stock's 21 ticks of 60/13 ms between two steps */
#define SRT_RISE_STEPS 18u

struct srt_player {
	struct srt_reader reader;
	struct srt_route route;
	const struct srt_out *out;
	void *ctx;
	uint32_t elapsed_ms;
	uint32_t note_deadline; /* the clock's ms, 0: no note timer */
	uint32_t ramp_deadline; /* the rise's timer, 0: none */
	uint32_t note_ms;   /* the playing note's length */
	uint8_t gain_now;
	uint8_t mono_saved; /* MONO_CONTROL as read at the first note, for the end */
	bool mono_read;
	unsigned int ramp_step; /* SRT_RISE_STEPS down to 0 */
	bool active;
	bool ringer_on, vibra_on, dsp_on;
};

/* Starts: the first note plays at once (facts 12-14). 0 or -EBADMSG for another target. */
int srt_player_start(
    struct srt_player *p, const uint8_t *words, size_t n, const struct srt_route *route,
    const struct srt_out *out, void *ctx);
/* Stops: the outputs off, MONO_CONTROL restored as at an end (fact 17). Safe when idle. */
void srt_player_stop(struct srt_player *p);
/*
 * The clock: call whenever time may have passed (now in ms, the player's own time base).
 * Expires the note timer and the steps of the rise that are due, in order, at most `budget`
 * events (a looping tone would never let the caller go otherwise); returns how many are still
 * due. Returns 1 while the tone plays, 0 once it has ended.
 */
int srt_player_clock(struct srt_player *p, uint32_t now_ms, unsigned int budget);
/* The ms at which the next timer expires (the sooner of the two); 0 when none runs. */
uint32_t srt_player_next_deadline(const struct srt_player *p);

/* The note's length in stock ticks: duration x 1300 / 6 / 1000, at least 1 (fact 16). */
static inline uint32_t srt_note_ticks(uint16_t duration) {
	uint32_t t = (uint32_t)duration * 1300u / 6u / 1000u;

	return t ? t : 1u;
}

/* A stock tick lasts one TDMA frame (60/13 ms). */
static inline uint32_t srt_note_ms(uint16_t duration) {
	return srt_note_ticks(duration) * 60u / 13u;
}

#ifdef __cplusplus
}
#endif
