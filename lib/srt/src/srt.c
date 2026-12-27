/* SPDX-License-Identifier: MIT */
/*
 * SRT tones (doc/hw/srt.md). The reader follows the stock's parser srt_next_event: a note is the
 * voice count in frequency words and a duration; a word from 0xFF00 on is a command, read like a
 * note and followed in the same call. The player follows the stock's note timer (A06E6998),
 * its expiry (A06E6786), the rise's tick (A06E6648), srt_play_note (A06E638A) and the stop
 * (A06E6934), in their order of outputs. No I/O: the clock is driven, the hardware is callbacks.
 */
#include <errno.h>
#include <math.h>
#include <string.h>

#include <srt/srt.h>

#define SRT_COMMAND_FIRST 0xFF00u
#define SRT_NO_REPEATS   (-1)

static uint16_t word(const struct srt_reader *r, size_t at) {
	return at < r->n ? (uint16_t)(r->words[2 * at] | r->words[2 * at + 1] << 8) : 0;
}

static int end(struct srt_reader *r, struct srt_event *ev, enum srt_event_type type, uint16_t arg) {
	r->ended = true;
	ev->type = type;
	ev->arg = arg;
	return 1;
}

int srt_next(struct srt_reader *r, struct srt_event *ev) {
	size_t at;

	ev->type = SRT_EV_NOTE;
	ev->kind = SRT_NOTE_TONE;
	ev->voices = 0;
	ev->freq[0] = ev->freq[1] = ev->freq[2] = 0;
	ev->duration = 0;
	ev->arg = 0;
	ev->at = r->pos;
	if (r->ended)
		return 0;

	/* A marker can loop over commands without ever yielding a note. Limit work
	 * per event to one record's worth of words. Loops with notes keep playing. */
	size_t budget = r->n;
	for (;;) {
		uint16_t w;

		at = r->pos;
		if (at >= r->n)
			return end(r, ev, SRT_EV_END, 0); /* the stream ended normally (fact 1) */
		/* The note: fewer words than voices + 1 left is an error end (fact 2). */
		if (r->n - at < (size_t)r->voices + 1u)
			return end(r, ev, SRT_EV_BAD, word(r, at));
		for (unsigned int i = 0; i < 3; i++)
			ev->freq[i] = i < r->voices ? word(r, at + i) : 0;
		ev->voices = r->voices;
		ev->duration = word(r, at + r->voices);
		r->pos = at + r->voices + 1u;
		ev->at = at;

		w = ev->freq[0];
		if (w < SRT_COMMAND_FIRST)
			return 1;
		if (w == SRT_VIBRA) {
			ev->kind = SRT_NOTE_VIBRA;
			return 1;
		}
		if (w == SRT_NOTHING) {
			ev->kind = SRT_NOTE_PAUSE;
			return 1;
		}
		/* A command: its argument is the duration word (facts 4-8). */
		if (!budget--)
			return end(r, ev, SRT_EV_BAD, w);
		switch (w) {
			case SRT_DROP_LOOP:
				r->repeats = SRT_NO_REPEATS;
				break;
			case SRT_VOICES:
				if (ev->duration < 1 || ev->duration > 3)
					return end(r, ev, SRT_EV_BAD, ev->duration);
				r->voices = (uint8_t)ev->duration;
				break;
			case SRT_MARKER:
				r->marker = r->pos;
				break;
			case SRT_LOOP:
				r->loops++;
				r->pos = r->marker;
				break;
			case SRT_REPEAT_END:
				if (r->repeats == SRT_NO_REPEATS) {
					r->repeats = (int32_t)ev->duration - 2;
					if (ev->duration == 1)
						return end(r, ev, SRT_EV_END, 0);
				} else if (r->repeats == 0) {
					r->repeats = SRT_NO_REPEATS;
					return end(r, ev, SRT_EV_END, 0);
				} else {
					r->repeats--;
				}
				r->pos = r->marker;
				break;
			case SRT_REPEAT:
				if (r->repeats == SRT_NO_REPEATS) {
					r->repeats = (int32_t)ev->duration - 2;
					if (ev->duration == 1)
						break;
				} else if (r->repeats == 0) {
					r->repeats = SRT_NO_REPEATS;
					break;
				} else {
					r->repeats--;
				}
				r->pos = r->marker;
				break;
			default:
				if (w >= SRT_END_FIRST && w <= SRT_END_LAST)
					return end(r, ev, SRT_EV_END, w);
				return end(r, ev, SRT_EV_BAD, w);
		}
	}
}

int srt_record_at(const uint8_t *data, size_t size, size_t at, const uint8_t **words, size_t *n) {
	if (at > size || size - at < 8 || data[at] != 'S' || data[at + 1] != 'R' || data[at + 2] != 'T' ||
	        data[at + 3] != 'F' || data[at + 4] || data[at + 5])
		return -EBADMSG;
	uint16_t len = (uint16_t)(data[at + 6] | data[at + 7] << 8);

	if (!len || len & 1u || len > size - at - 8)
		return -EBADMSG;
	*words = data + at + 8;
	*n = len / 2;
	return 0;
}

int srt_file(const uint8_t *data, size_t size, const uint8_t **words, size_t *n) {
	if (!srt_record_at(data, size, 0, words, n))
		return 0;
	if (size < 8 || memcmp(data, "SRTF", 4) || !(data[4] | data[5]))
		return -EBADMSG;
	*words = data + 4;
	*n = (size - 4) / 2;
	return 0;
}

int srt_table(const uint8_t *data, size_t size, size_t min_count, size_t *count) {
	size_t at = 0, k = 0;

	while (size - at >= 8 && data[at] == 'S') {
		const uint8_t *w;
		size_t n;
		int err = srt_record_at(data, size, at, &w, &n);

		if (err)
			break;
		at += 8 + n * 2;
		k++;
	}
	*count = k;
	return k >= min_count && k ? 0 : -EBADMSG;
}

/* --- The player ------------------------------------------------------------------------------ */

/* Fact 15: the ringer's gain codes at each step of the rise, which counts down from the last. */
static const uint8_t rise_gain[SRT_RISE_STEPS + 1] = {
        0, 8, 12, 15, 17, 19, 21, 23, 24, 26, 27, 28, 28, 28, 28, 28, 28, 28, 28};

static uint32_t deadline_after(uint32_t from, uint32_t ms) {
	uint32_t d = from + ms;

	return d ? d : 1u;
}

/* The note's length in ms of the stock's tick (one TDMA frame, 60/13 ms). */
static uint32_t note_ms(uint16_t duration) {
	return srt_note_ticks(duration) * 60u / 13u;
}

static void outputs_off(struct srt_player *p) {
	/* A06E5F30: the DSP, then the ringer, then the motor. */
	if (p->dsp_on) {
		static const uint16_t none[3];
		int16_t block[9];

		srt_dsp_block(&p->route, none, block);
		p->out->dsp(p->ctx, block);
		p->dsp_on = false;
	}
	if (p->ringer_on) {
		p->out->ringer(p->ctx, 0);
		p->ringer_on = false;
	}
	if (p->vibra_on) {
		p->out->vibra(p->ctx, 0);
		p->vibra_on = false;
	}
}

static void finish(struct srt_player *p, enum srt_end why) {
	outputs_off(p);
	p->note_deadline = 0;
	p->ramp_deadline = 0;
	p->ramp_step = 0;
	p->active = false;
	/* MONO_CONTROL back as it was (A06E67F4); a failed tone leaves it (A06E6824). */
	if (why != SRT_END_FAILED && p->route.target != SRT_TARGET_DSP && p->mono_read)
		p->out->mono_set(p->ctx, p->mono_saved);
	if (p->out->ended)
		p->out->ended(p->ctx, why, p->elapsed_ms);
}

/* A digital resonator per voice: the coefficient cos w and the first value sin w, w the angle a
 * sample takes (fact 20). Only the first value carries the volume. */
void srt_dsp_block(const struct srt_route *route, const uint16_t freq[3], int16_t block[9]) {
	const float rate = route->dsp_rate ? (float)route->dsp_rate : 8000.0f;

	block[0] = 7; /* the generator's place in the script's graph */
	block[1] = route->dsp_param[0];
	block[2] = route->dsp_param[1];
	for (unsigned int i = 0; i < 3; i++) {
		const float w = 6.2831853f * (float)freq[i] / rate;
		const bool on = freq[i] > 50u;

		block[3 + i] = on ? (int16_t)(cosf(w) * 32767.0f) : 0;
		block[6 + i] = on ? (int16_t)(sinf(w) * 327.67f * (float)route->dsp_volume) : 0;
	}
}

/* Facts 18 and 19: a note with a frequency the stock refuses makes no sound; the tone goes on. */
static void play_note(struct srt_player *p, const struct srt_event *ev) {
	const enum srt_target t = p->route.target;

	if (ev->kind == SRT_NOTE_PAUSE)
		return;
	if (ev->kind == SRT_NOTE_VIBRA) {
		if (p->note_ms && p->out->vibra && p->out->vibra(p->ctx, p->note_ms) == 0)
			p->vibra_on = true;
		return;
	}
	for (unsigned int i = 0; i < ev->voices; i++)
		if (ev->freq[i] >= SRT_FREQ_LIMIT)
			return;
	if (t != SRT_TARGET_RINGER && p->out->dsp) {
		int16_t block[9];

		srt_dsp_block(&p->route, ev->freq, block);
		p->dsp_on = p->out->dsp(p->ctx, block) == 0;
	}
	if (t != SRT_TARGET_DSP)
		p->ringer_on = p->out->ringer(p->ctx, ev->freq[0]) == 0 && ev->freq[0] != 0;
}

/* The next note, or the tone's end. */
static void begin_note(struct srt_player *p, uint32_t now) {
	struct srt_event ev;

	if (srt_next(&p->reader, &ev) == 0)
		return;
	if (ev.type != SRT_EV_NOTE) {
		finish(p, ev.type == SRT_EV_END ? SRT_END_DONE : SRT_END_FAILED);
		return;
	}
	p->note_ms = note_ms(ev.duration);
	play_note(p, &ev);
	p->note_deadline = deadline_after(now, p->note_ms);
}

/* The ringer's path and gain, once for the whole tone (fact 14, A06E6998). */
static void open_ringer(struct srt_player *p) {
	uint8_t mono = 0;
	const bool known = p->out->mono_get && p->out->mono_get(p->ctx, &mono) == 0;

	if (known) {
		p->mono_saved = mono;
		p->mono_read = true;
	}
	if (p->route.gain != SRT_GAIN_FULL && (!known || mono != SRT_MONO_RING)) {
		p->out->gain_set(p->ctx, SRT_GAIN_FULL);
		p->out->mono_set(p->ctx, SRT_MONO_RING);
	}
	p->gain_now = p->route.gain;
	if (p->route.rise && rise_gain[SRT_RISE_STEPS] > p->route.gain) {
		p->ramp_step = SRT_RISE_STEPS;
		p->gain_now = rise_gain[SRT_RISE_STEPS];
		p->ramp_deadline = SRT_RISE_MS;
	}
	p->out->gain_set(p->ctx, p->gain_now);
}

/* Fact 15 (A06E6648): the next code, not below the target, whatever the notes do. */
static void ramp_tick(struct srt_player *p) {
	uint8_t g;

	if (p->ramp_step)
		p->ramp_step--;
	g = rise_gain[p->ramp_step];
	if (g < p->route.gain)
		g = p->route.gain;
	p->gain_now = g;
	p->out->gain_set(p->ctx, g);
	p->ramp_deadline = g > p->route.gain ? p->ramp_deadline + SRT_RISE_MS : 0;
}

int srt_player_start(
    struct srt_player *p, const uint8_t *words, size_t n, const struct srt_route *route,
    const struct srt_out *out, void *ctx) {
	if ((route->target != SRT_TARGET_DSP && route->target != SRT_TARGET_MIXED &&
	     route->target != SRT_TARGET_RINGER) || !out || !out->gain_set || !out->mono_set ||
	        !out->ringer)
		return -EBADMSG;
	srt_player_stop(p);
	srt_reader_init(&p->reader, words, n);
	p->route = *route;
	p->out = out;
	p->ctx = ctx;
	p->elapsed_ms = 0;
	p->note_ms = 0;
	p->note_deadline = 0;
	p->ramp_deadline = 0;
	p->ramp_step = 0;
	p->mono_read = false;
	p->mono_saved = 0;
	p->ringer_on = p->vibra_on = p->dsp_on = false;
	p->active = true;
	if (route->target != SRT_TARGET_DSP)
		open_ringer(p);
	begin_note(p, 0);
	return 0;
}

void srt_player_stop(struct srt_player *p) {
	if (p->active)
		finish(p, SRT_END_STOPPED);
}

int srt_player_clock(struct srt_player *p, uint32_t now, unsigned int budget) {
	unsigned int events = 0;

	while (p->active) {
		uint32_t next = srt_player_next_deadline(p);

		if (!next || now < next)
			break;
		if (next == p->note_deadline) {
			/* A06E6786: the outputs off, the time counted, the next note. */
			outputs_off(p);
			p->elapsed_ms += p->note_ms;
			p->note_deadline = 0;
			begin_note(p, now);
		} else {
			ramp_tick(p);
		}
		if (++events >= budget)
			break;
	}
	if (!p->active)
		return 0;
	uint32_t next = srt_player_next_deadline(p);

	return next && now >= next ? 1 : 0;
}

uint32_t srt_player_next_deadline(const struct srt_player *p) {
	uint32_t next = 0;

	if (p->note_deadline)
		next = p->note_deadline;
	if (p->ramp_deadline && (!next || p->ramp_deadline < next))
		next = p->ramp_deadline;
	return next;
}
