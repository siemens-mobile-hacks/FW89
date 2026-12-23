/* SPDX-License-Identifier: MIT */
/*
 * SRT tones (doc/hw/srt.md). The reader follows the stock's parser FUN_a06e64f8: a note is the
 * voice count in frequency words and a duration; a word from 0xFF00 on is a command, read like a
 * note and followed in the same call. The player follows the stock's note timer (A06E6998),
 * its expiry (A06E6786), the crescendo tick (A06E6648), srt_play_note (A06E638A) and the stop
 * (A06E6934), in their order of outputs. No I/O: the clock is driven, the hardware is callbacks.
 */
#include <errno.h>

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

static uint32_t deadline_after(uint32_t from, uint32_t ms) {
	uint32_t d = from + ms;

	return d ? d : 1u;
}

/* The note's length in ms of the stock's tick (one TDMA frame, 60/13 ms). */
static uint32_t note_ms(uint16_t duration) {
	return srt_note_ticks(duration) * 60u / 13u;
}

static void outputs_off(struct srt_player *p) {
	/* FUN_a06e5f30: the DSP block, then the ringer, then the motor. */
	if (p->dsp_on) {
		if (p->out->dsp_off)
			p->out->dsp_off(p->ctx);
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

/* srt_play_note (facts 18-19): a word above 0xFA0 makes no sound; the tone goes on. */
static void play_note(struct srt_player *p, const struct srt_event *ev) {
	bool ok = true;

	if (ev->kind == SRT_NOTE_PAUSE)
		return;
	if (ev->kind == SRT_NOTE_VIBRA) {
		if (p->note_ms && p->out->vibra && p->out->vibra(p->ctx, p->note_ms) == 0)
			p->vibra_on = true;
		return;
	}
	for (unsigned int i = 0; i < ev->voices; i++)
		ok = ok && ev->freq[i] <= SRT_MAX_FREQ;
	if (!ok)
		return;

	enum srt_target t = p->route.target;

	if ((t == SRT_TARGET_DSP || t == SRT_TARGET_MIXED) && p->out->dsp) {
		/* The DSP block (fact 20): command 7, the route's two words, then a value and an
		 * amplitude per voice. Stock-unverified: the stock shapes each voice's value with
		 * its volume and a sine of the word; FW89 has no model of command 7 (doc/hw/srt.md). */
		int16_t block[9];

		block[0] = 7;
		block[1] = p->route.dsp_param[0];
		block[2] = p->route.dsp_param[1];
		for (unsigned int i = 0; i < 3; i++)
			block[3 + 2 * i] = block[4 + 2 * i] = i < ev->voices ? (int16_t)ev->freq[i] : 0;
		if (p->out->dsp(p->ctx, block) == 0)
			p->dsp_on = true;
	}
	if (t == SRT_TARGET_MIXED || t == SRT_TARGET_RINGER) {
		int err = p->out->ringer(p->ctx, ev->freq[0]);

		p->ringer_on = err == 0 && ev->freq[0] != 0;
	}
}

/* A note's start (A06E6998): the PMIC registers as they are, the ringer path on, the crescendo
 * from its top code while the current gain is below the target, the outputs, the timer. */
static void begin_note(struct srt_player *p, uint32_t now) {
	struct srt_event ev;
	uint8_t gain = 0, mono = 0;
	bool known = p->out->gain_get && p->out->mono_get && p->out->gain_get(p->ctx, &gain) == 0 &&
	             p->out->mono_get(p->ctx, &mono) == 0;

	(void)gain;
	if (srt_next(&p->reader, &ev) == 0)
		return;
	if (!p->mono_read && known) {
		p->mono_saved = mono;
		p->mono_read = true;
	}
	if (ev.type != SRT_EV_NOTE) {
		finish(p, ev.type == SRT_EV_END ? SRT_END_DONE : SRT_END_FAILED);
		return;
	}
	if (p->route.target != SRT_TARGET_DSP && p->route.gain != SRT_GAIN_FULL &&
	        (!known || mono != SRT_MONO_RING)) {
		p->out->gain_set(p->ctx, SRT_GAIN_FULL);
		p->out->mono_set(p->ctx, SRT_MONO_RING);
	}
	if (p->route.crescendo && p->gain_now > p->route.gain) {
		p->ramp_step = SRT_CRESCENDO_STEPS;
		p->gain_now = (*p->route.crescendo)[18];
		p->out->gain_set(p->ctx, p->gain_now);
		p->ramp_deadline = deadline_after(now, SRT_CRESCENDO_MS);
	} else {
		p->gain_now = p->route.gain;
		p->out->gain_set(p->ctx, p->gain_now);
	}
	p->note_ms = note_ms(ev.duration);
	play_note(p, &ev);
	p->note_deadline = deadline_after(now, p->note_ms);
}

/* The crescendo tick (A06E6648): the next code, not below the target; the timer again while
 * the current gain is still below it. */
static void ramp_tick(struct srt_player *p, uint32_t now) {
	uint8_t g;

	if (!p->route.crescendo || p->ramp_step == 0) {
		p->ramp_deadline = 0;
		return;
	}
	p->ramp_step--;
	g = (*p->route.crescendo)[p->ramp_step];
	if (g < p->route.gain)
		g = p->route.gain;
	p->gain_now = g;
	p->out->gain_set(p->ctx, g);
	if (g > p->route.gain)
		p->ramp_deadline = deadline_after(p->ramp_deadline + SRT_CRESCENDO_MS > now ?
		                                  p->ramp_deadline : now, SRT_CRESCENDO_MS);
	else
		p->ramp_deadline = 0;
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
	/* FUN_a06e68ac: the current gain starts at the crescendo's top code. */
	p->gain_now = route->crescendo ? (*route->crescendo)[18] : route->gain;
	p->active = true;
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
			ramp_tick(p, now);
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
