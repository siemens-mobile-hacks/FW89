/* SPDX-License-Identifier: MIT */
/*
 * lib/srt: the stock's SRT tone reader (doc/hw/srt.md, facts 1-9) and player (facts 10-23) on
 * synthetic streams, and with FW89_FULLFLASH_EL71 set on the stock's own table of 42 tones
 * (facts S1-S3), read from the file at run time.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "srt/render.h"
#include "srt/srt.h"

/* --- The reader ------------------------------------------------------------------------------ */

/* The notes before the first end; *last: what that call returned (1: an end event). */
static size_t notes(const uint16_t *w, size_t n, size_t cap, struct srt_event *out, int *last) {
	struct srt_reader r;
	size_t k = 0;
	int ret = 1;

	srt_reader_init(&r, (const uint8_t *)w, n);
	while (k < cap && (ret = srt_next(&r, &out[k])) == 1 && out[k].type == SRT_EV_NOTE)
		k++;
	if (last)
		*last = ret;
	return k;
}

static void one_event(const uint16_t *w, size_t n, struct srt_event *ev) {
	struct srt_reader r;

	srt_reader_init(&r, (const uint8_t *)w, n);
	srt_next(&r, ev);
}

static void test_reader_notes(void) {
	/* A command is read like a note, so an end word has a word after it as long as it is
	 * not the stream's end: a lone one is a cut note (an error end, fact 2). */
	static const uint16_t one[] = {4, 40, 0xFFFB, 0};
	static const uint16_t three[] = {0xFFF6, 3, 4, 8, 12, 40, 0xFFF6, 0, 0, 1, 5, 25, 0xFFFC, 0};
	static const uint16_t vibra[] = {0xFFF1, 30, 1, 10, 0xFFFB, 0};
	static const uint16_t nothing[] = {0xFFFF, 5, 0xFFFD, 0};
	struct srt_event ev[8];
	int last;

	CHECK_INT(notes(one, 4, 8, ev, &last), 1);
	CHECK_INT(last, 1);
	CHECK_INT(ev[0].type, SRT_EV_NOTE);
	CHECK_INT(ev[0].kind, SRT_NOTE_TONE);
	CHECK_INT(ev[0].voices, 1);
	CHECK_INT(ev[0].freq[0], 4);
	CHECK_INT(ev[0].duration, 40);
	{
		struct srt_reader r;

		srt_reader_init(&r, (const uint8_t *)one, 4);
		CHECK_INT(srt_next(&r, &ev[0]), 1);
		CHECK_INT(srt_next(&r, &ev[1]), 1);
		CHECK_INT(ev[1].type, SRT_EV_END);
		CHECK_INT(ev[1].arg, 0xFFFB);
		CHECK_INT(srt_next(&r, &ev[1]), 0);
	}

	CHECK_INT(notes(three, 14, 8, ev, &last), 2);
	CHECK_INT(ev[0].voices, 3);
	CHECK_INT(ev[0].freq[0], 4);
	CHECK_INT(ev[0].freq[1], 8);
	CHECK_INT(ev[0].freq[2], 12);
	CHECK_INT(ev[0].duration, 40);
	CHECK_INT(ev[1].voices, 1); /* FFF6 0 0 1: three voices read it, one comes out */
	CHECK_INT(ev[1].freq[0], 5);
	CHECK_INT(ev[1].duration, 25);
	{
		struct srt_reader r;

		srt_reader_init(&r, (const uint8_t *)three, 14);
		srt_next(&r, &ev[0]);
		srt_next(&r, &ev[1]);
		CHECK_INT(srt_next(&r, &ev[2]), 1);
		CHECK_INT(ev[2].type, SRT_EV_END);
		CHECK_INT(ev[2].arg, 0xFFFC);
	}

	CHECK_INT(notes(vibra, 6, 8, ev, &last), 2);
	CHECK_INT(ev[0].kind, SRT_NOTE_VIBRA);
	CHECK_INT(ev[0].freq[0], SRT_VIBRA);
	CHECK_INT(ev[0].duration, 30);
	CHECK_INT(ev[1].kind, SRT_NOTE_TONE);
	CHECK_INT(notes(nothing, 4, 8, ev, &last), 1);
	CHECK_INT(ev[0].kind, SRT_NOTE_PAUSE);
	CHECK_INT(last, 1);
}

static void test_reader_errors(void) {
	static const uint16_t cut[] = {0xFFF6, 3, 4, 8};
	static const uint16_t bad_voices[] = {0xFFF6, 7, 1, 10};
	static const uint16_t bad_command[] = {1, 10, 0xFFF2, 0};
	static const uint16_t bad_first[] = {0xFFF0, 0};
	static const uint16_t late_command[] = {0xFFF6, 2, 4, 0xFFF6, 10};
	static const uint16_t arg_cut[] = {0xFFF6};
	struct srt_event ev, ev2[8];
	int last;

	one_event((const uint16_t[]){SRT_MARKER, 0, SRT_LOOP, 0}, 4, &ev);
	CHECK_INT(ev.type, SRT_EV_BAD);
	one_event(cut, 4, &ev);
	CHECK_INT(ev.type, SRT_EV_BAD);
	one_event(bad_voices, 4, &ev);
	CHECK_INT(ev.type, SRT_EV_BAD);
	CHECK_INT(ev.arg, 7);
	CHECK_INT(notes(bad_command, 4, 8, ev2, &last), 1);
	CHECK_INT(ev2[1].type, SRT_EV_BAD);
	CHECK_INT(ev2[1].arg, 0xFFF2);
	one_event(bad_first, 2, &ev);
	CHECK_INT(ev.type, SRT_EV_BAD);
	CHECK_INT(ev.arg, 0xFFF0);
	/* Only the first word decides (fact 3): a command among the other voices is a frequency. */
	one_event(late_command, 5, &ev);
	CHECK_INT(ev.type, SRT_EV_NOTE);
	CHECK_INT(ev.freq[1], 0xFFF6);
	one_event(arg_cut, 1, &ev);
	CHECK_INT(ev.type, SRT_EV_BAD);
	CHECK_INT(ev.arg, 0xFFF6);
	/* The stream's end after a note is a normal end. */
	{
		struct srt_reader r;

		srt_reader_init(&r, (const uint8_t *)(const uint16_t[]){1, 2}, 2);
		CHECK_INT(srt_next(&r, &ev), 1);
		CHECK_INT(ev.type, SRT_EV_NOTE);
		CHECK_INT(srt_next(&r, &ev), 1);
		CHECK_INT(ev.type, SRT_EV_END);
		CHECK_INT(ev.arg, 0);
	}
}

static void test_reader_commands(void) {
	static const uint16_t thrice[] = {0xFFFA, 0, 4, 20, 0xFFF9, 3, 5, 25, 0xFFFD, 0};
	static const uint16_t forever[] = {0xFFFA, 0, 4, 20, 0xFFF8, 0};
	static const uint16_t drop[] = {0xFFFA, 0, 4, 20, 0xFFF7, 5, 5, 25, 0xFFF5, 0, 6, 30, 0xFFFB, 0};
	static const uint16_t repeat_one[] = {0xFFFA, 0, 4, 20, 0xFFF7, 1, 5, 25, 0xFFFB, 0};
	static const uint16_t end_one[] = {0xFFFA, 0, 4, 20, 0xFFF9, 1};
	static const uint16_t twice[] = {0xFFFA, 0, 4, 20, 0xFFF9, 2};
	struct srt_reader r;
	struct srt_event ev;

	srt_reader_init(&r, (const uint8_t *)thrice, 10);
	CHECK_INT(srt_next(&r, &ev), 1); /* the marker's words read as a note; the next event */
	CHECK_INT(ev.freq[0], 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);
	CHECK_INT(ev.arg, 0); /* the third pass of the block ends the tone: FFFD is never read */

	srt_reader_init(&r, (const uint8_t *)forever, 6);
	for (int i = 0; i < 5; i++) {
		CHECK_INT(srt_next(&r, &ev), 1);
		CHECK_INT(ev.freq[0], 4);
	}

	/* FFF7 5: five passes of the block, the fifth goes on. */
	srt_reader_init(&r, (const uint8_t *)drop, 14);
	srt_next(&r, &ev);
	for (int i = 0; i < 4; i++) {
		CHECK_INT(srt_next(&r, &ev), 1);
		CHECK_INT(ev.freq[0], 4);
	}
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 5); /* FFF5: given up anyway; the stream goes on */
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 6);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);
	CHECK_INT(ev.arg, 0xFFFB);

	srt_reader_init(&r, (const uint8_t *)repeat_one, 10);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 5);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);

	srt_reader_init(&r, (const uint8_t *)end_one, 6);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);

	srt_reader_init(&r, (const uint8_t *)twice, 6);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.freq[0], 4);
	CHECK_INT(srt_next(&r, &ev), 1);
	CHECK_INT(ev.type, SRT_EV_END);
	CHECK_INT(ev.arg, 0);
}

static void test_records(void) {
	static const uint8_t table[] = {
		'S', 'R', 'T', 'F', 0, 0, 6, 0, 4, 0, 20, 0, 0xFB, 0xFF,
		'S', 'R', 'T', 'F', 0, 0, 4, 0, 1, 0, 2, 0,
		0xFF, 0xFF, 0xFF,
	};
	const uint8_t *w;
	size_t n;

	CHECK_INT(srt_record_at(table, sizeof(table), 0, &w, &n), 0);
	CHECK_INT(n, 3);
	CHECK_INT(w[0], 4);
	CHECK_INT(srt_record_at(table, sizeof(table), 14, &w, &n), 0);
	CHECK_INT(n, 2);
	CHECK_INT(srt_record_at(table, sizeof(table), SIZE_MAX, &w, &n), -EBADMSG);
	CHECK_INT(srt_record_at(table, sizeof(table), 22, &w, &n), -EBADMSG);
	CHECK_INT(srt_record_at(table, 20, 14, &w, &n), -EBADMSG);
	CHECK_INT(srt_table(table, sizeof(table), 2, &n), 0);
	CHECK_INT(n, 2);
	CHECK_INT(srt_table(table, sizeof(table), 3, &n), -EBADMSG);

	static const uint8_t bare[] = {'S', 'R', 'T', 'F', 0xFA, 0xFF, 1, 0, 0xB8, 1, 100, 0, 0xF9, 0xFF, 2, 0};
	CHECK_INT(srt_file(table, sizeof(table), &w, &n), 0);
	CHECK_INT(n, 3);
	CHECK_INT(srt_file(bare, sizeof(bare), &w, &n), 0);
	CHECK(w == bare + 4 && n == 6);
	CHECK_INT(srt_record_at(bare, sizeof(bare), 0, &w, &n), -EBADMSG);
	CHECK_INT(srt_file(bare, 7, &w, &n), -EBADMSG);
	CHECK_INT(srt_file(table, 13, &w, &n), -EBADMSG);
	CHECK_INT(srt_file((const uint8_t *)"1\n00:00:01,000", 14, &w, &n), -EBADMSG);
	CHECK_INT(srt_note_ticks(200), 43);
	CHECK_INT(srt_note_ticks(0), 1);
}

/* --- The player ------------------------------------------------------------------------------ */

enum { OP_END };

struct log {
	char text[64][64];
	unsigned int n;
	uint32_t ms[64];
};

static void put(struct log *l, uint32_t ms, const char *s) {
	if (l->n < 64) {
		snprintf(l->text[l->n], 64, "%s", s);
		l->ms[l->n] = ms;
		l->n++;
	}
}

struct fake {
	struct log l;
	uint32_t now;
	unsigned int ring;
	uint8_t gain, mono;
	unsigned int ended;
	enum srt_end end;
	uint32_t elapsed;
};

static int f_gain_get(void *ctx, uint8_t *v) {
	struct fake *f = ctx;

	*v = f->gain;
	return 0;
}

static int f_mono_get(void *ctx, uint8_t *v) {
	struct fake *f = ctx;

	*v = f->mono;
	return 0;
}

static int f_gain_set(void *ctx, uint8_t v) {
	struct fake *f = ctx;
	char s[64];

	f->gain = v;
	snprintf(s, sizeof(s), "gain %u", v);
	put(&f->l, f->now, s);
	return 0;
}

static int f_mono_set(void *ctx, uint8_t v) {
	struct fake *f = ctx;
	char s[64];

	f->mono = v;
	snprintf(s, sizeof(s), "mono %u", v);
	put(&f->l, f->now, s);
	return 0;
}

static int f_ringer(void *ctx, unsigned int note) {
	struct fake *f = ctx;
	char s[64];

	snprintf(s, sizeof(s), note ? "ring %u" : "ring off", note);
	put(&f->l, f->now, s);
	return 0;
}

static int f_vibra(void *ctx, uint32_t ms) {
	struct fake *f = ctx;

	CHECK(ms == 0 || ms == 498);
	put(&f->l, f->now, ms ? "vibra" : "vibra off");
	return 0;
}

static int f_dsp(void *ctx, const int16_t block[9]) {
	struct fake *f = ctx;
	char s[64];

	CHECK_INT(block[0], 7);
	CHECK(block[1] == 2048 && block[2] == 16384);
	snprintf(s, sizeof(s), "dsp %d,%d,%d %d,%d,%d", block[3], block[4], block[5], block[6],
	        block[7], block[8]);
	put(&f->l, f->now, s);
	return 0;
}

static void f_ended(void *ctx, enum srt_end end, uint32_t elapsed) {
	struct fake *f = ctx;

	f->ended++;
	f->end = end;
	f->elapsed = elapsed;
	put(&f->l, f->now, "ended");
}

static const struct srt_out fake_out = {
        .gain_get = f_gain_get,
        .mono_get = f_mono_get,
        .gain_set = f_gain_set,
        .mono_set = f_mono_set,
        .ringer = f_ringer,
        .vibra = f_vibra,
        .dsp = f_dsp,
        .ended = f_ended,
};

static int f_count_ringer(void *ctx, unsigned int note) {
	struct fake *f = ctx;

	if (note)
		f->ring++;
	return 0;
}

static const struct srt_out count_out = {
	.gain_set = f_gain_set, .mono_set = f_mono_set, .ringer = f_count_ringer,
	.ended = f_ended,
};

static const struct srt_out plain_out = {
	.gain_set = f_gain_set, .mono_set = f_mono_set, .ringer = f_ringer,
};

/* Runs the clock to `until` in steps of a ms. */
static void run(struct srt_player *p, struct fake *f, uint32_t until) {
	for (; f->now < until && p->active; f->now++)
		srt_player_clock(p, f->now, 16);
}

static void test_player_ringer(void) {
	/* One note and a pause, forever (the stock's first tone): 43 stock ticks, 198 ms each. */
	static const uint16_t loop[] = {0xFFFA, 0, 0x1A9, 200, 0xFFFF, 200, 0xFFF8, 0};
	/* A note of 2500 ms and an end at once: 541 ticks, 2496 ms. */
	static const uint16_t once[] = {0x1A9, 2500, 0xFFF9, 1};
	static const uint16_t bad[] = {0x1A9, 100, 0xFFF2, 0};
	static const uint16_t loud[] = {4000, 100, 0xFFFB, 0};
	static const uint16_t chord[] = {0xFFF6, 2, 425, 50, 100, 1000, 4000, 100};
	static const uint16_t thrice[] = {0xFFFA, 0, 1, 100, 0xFFF9, 3};
	struct srt_player p;
	struct fake f, g = {.gain = 0x10, .mono = 4};
	struct srt_route route = {.target = SRT_TARGET_RINGER,
	        .gain = 0x10,
	        .dsp_param = {2048, 16384},
	        .dsp_volume = 100};

	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)loop, 8, &route, &fake_out, &f), 0);
	CHECK_INT(f.l.n, 4);
	CHECK_STR(f.l.text[0], "gain 57"); /* the ringer path on, as the stock writes it */
	CHECK_STR(f.l.text[1], "mono 4");
	CHECK_STR(f.l.text[2], "gain 16"); /* the target gain at once: no rise asked for */
	CHECK_STR(f.l.text[3], "ring 425");
	CHECK(p.active);
	CHECK_INT(srt_player_next_deadline(&p), 198);
	run(&p, &f, 197);
	CHECK_INT(f.l.n, 4);
	run(&p, &f, 199);
	CHECK_INT(f.l.n, 5);
	CHECK_STR(f.l.text[4], "ring off");
	run(&p, &f, 400); /* the gain is set once a tone, not once a note */
	CHECK_INT(f.l.n, 6);
	CHECK_STR(f.l.text[5], "ring 425");
	CHECK_INT(f.l.ms[5], 396);
	CHECK(p.active);
	CHECK_INT(srt_player_clock(&p, 100000, 4), 0); /* the budget ends the pass; it loops on */
	CHECK(p.active);
	srt_player_stop(&p);
	CHECK_INT(f.ended, 1);
	CHECK_INT(f.end, SRT_END_STOPPED);
	CHECK_INT(f.mono, 0); /* MONO_CONTROL back as it was */
	CHECK(!p.active);
	CHECK_INT(srt_player_clock(&p, 100000, 4), 0);
	srt_player_stop(&p);
	CHECK_INT(f.ended, 1);

	/* The registers already as the stock wants them: the gain and the note, nothing else. */
	route.gain = SRT_GAIN_FULL;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)loop, 8, &route, &fake_out, &g), 0);
	CHECK_INT(g.l.n, 2);
	CHECK_STR(g.l.text[0], "gain 57");
	CHECK_STR(g.l.text[1], "ring 425");
	srt_player_stop(&p);
	CHECK_INT(g.mono, 4);

	route.gain = 0x10;
	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)once, 4, &route, &fake_out, &f), 0);
	run(&p, &f, 2495);
	CHECK(p.active);
	run(&p, &f, 3000);
	CHECK(!p.active);
	CHECK_INT(f.ended, 1);
	CHECK_INT(f.end, SRT_END_DONE);
	CHECK_INT(f.elapsed, 2496);
	CHECK_STR(f.l.text[f.l.n - 3], "ring off");
	CHECK_STR(f.l.text[f.l.n - 2], "mono 0");
	CHECK_STR(f.l.text[f.l.n - 1], "ended");
	CHECK_INT(f.mono, 0);

	/* A bad command ends the tone when the note before it is over, and leaves MONO_CONTROL. */
	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)bad, 4, &route, &fake_out, &f), 0);
	CHECK(p.active);
	run(&p, &f, 500);
	CHECK(!p.active);
	CHECK_INT(f.end, SRT_END_FAILED);
	CHECK_INT(f.mono, 4);

	/* 4000 Hz is refused as on the stock; the tone goes on to its end. */
	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)loud, 4, &route, &fake_out, &f), 0);
	CHECK_INT(p.ringer_on, 0);
	run(&p, &f, 500);
	CHECK_INT(f.end, SRT_END_DONE);
	CHECK_INT(f.elapsed, 96); /* 21 ticks */

	/* Three passes of 100 ms (21 ticks, 96 ms). */
	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)thrice, 6, &route, &fake_out, &f), 0);
	run(&p, &f, 2000);
	CHECK_INT(f.ended, 1);
	CHECK_INT(f.end, SRT_END_DONE);
	CHECK_INT(f.elapsed, 288);

	/* The DSP-only target touches no PMIC register: the ringer's path stays off. */
	memset(&f, 0, sizeof(f));
	route.target = SRT_TARGET_DSP;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)once, 4, &route, &fake_out, &f), 0);
	CHECK_INT(f.l.n, 1);
	CHECK_STR(f.l.text[0], "dsp 30958,0,0 10735,0,0");
	run(&p, &f, 3000);
	CHECK(!p.active);
	CHECK_INT(f.l.n, 3);
	CHECK_STR(f.l.text[1], "dsp 0,0,0 0,0,0");
	CHECK_STR(f.l.text[2], "ended");

	/* The volume is on the first values alone, 50 Hz and less is no voice, and one refused voice
	 * silences its note. */
	memset(&f, 0, sizeof(f));
	route.dsp_volume = 50;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)chord, 8, &route, &fake_out, &f), 0);
	CHECK_STR(f.l.text[0], "dsp 30958,0,0 5367,0,0");
	run(&p, &f, 150);
	CHECK(p.active && !p.dsp_on);
	CHECK_INT(f.l.n, 2);
	srt_player_stop(&p);

	/* Without the DSP callback the synthesizer is silent; the ringer alone needs less. */
	memset(&f, 0, sizeof(f));
	route.target = SRT_TARGET_MIXED;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)once, 4, &route, &plain_out, &f), 0);
	CHECK_INT(p.ringer_on, 1);
	CHECK_INT(p.dsp_on, 0);
	CHECK_INT(f.mono, 4); /* unknown before: the stock's write stands */
	srt_player_stop(&p);
	route.target = 7;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)once, 4, &route, &plain_out, &f), -EBADMSG);
}

/* The rise goes on over the notes: its steps come every 97 ms from the tone's start. */
static void test_player_rise_vibra(void) {
	static const uint8_t steps[] = {28, 28, 28, 28, 28, 28, 28, 28, 27, 26, 24, 23, 21, 20};
	static const uint16_t tone[] = {0xFFF1, 500, 100, 500, 100, 1000, 0xFFFB, 0};
	struct srt_player p;
	struct fake f;
	struct srt_route route = {.target = SRT_TARGET_RINGER, .gain = 20, .rise = true};
	unsigned int step = 0;

	memset(&f, 0, sizeof(f));
	CHECK_INT(srt_player_start(&p, (const uint8_t *)tone, 8, &route, &fake_out, &f), 0);
	run(&p, &f, 5000);
	CHECK(!p.active);
	CHECK_STR(f.l.text[0], "gain 57");
	CHECK_STR(f.l.text[1], "mono 4");
	for (unsigned int i = 2; i < f.l.n; i++) {
		unsigned int g;

		if (sscanf(f.l.text[i], "gain %u", &g) != 1)
			continue;
		CHECK(step < sizeof(steps));
		if (step >= sizeof(steps))
			break;
		CHECK_INT(g, steps[step]);
		CHECK_INT(f.l.ms[i], step * SRT_RISE_MS);
		step++;
	}
	CHECK_INT(step, sizeof(steps));
	CHECK_STR(f.l.text[3], "vibra");
	CHECK_INT(f.end, SRT_END_DONE);
	CHECK_INT(f.elapsed, 498 + 498 + 996);

	/* The loudest level takes all 18 steps, one quieter than the rise's start none. */
	memset(&f, 0, sizeof(f));
	route.gain = 0;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)tone, 8, &route, &fake_out, &f), 0);
	run(&p, &f, 18 * SRT_RISE_MS);
	CHECK_INT(p.gain_now, 8);
	run(&p, &f, 18 * SRT_RISE_MS + 1);
	CHECK_INT(p.gain_now, 0);
	CHECK_INT(p.ramp_deadline, 0);
	srt_player_stop(&p);
	memset(&f, 0, sizeof(f));
	route.gain = 40;
	CHECK_INT(srt_player_start(&p, (const uint8_t *)tone, 8, &route, &fake_out, &f), 0);
	CHECK_STR(f.l.text[2], "gain 40");
	CHECK_INT(p.ramp_deadline, 0);
	srt_player_stop(&p);
}

static void test_stock_table(void) {
	const char *path = getenv("FW89_FULLFLASH_EL71");
	FILE *fp;
	static uint8_t data[1272];
	size_t count, total = 0;
	struct srt_player p;
	struct fake f;
	struct srt_route route = {.target = SRT_TARGET_RINGER, .gain = 0x10};

	if (!path)
		return; /* skipped */
	fp = fopen(path, "rb");
	CHECK(fp != NULL);
	if (!fp)
		return;
	CHECK_INT(fseek(fp, 0x216414, SEEK_SET), 0);
	CHECK_INT(fread(data, 1, sizeof(data), fp), (long long)sizeof(data));
	fclose(fp);
	CHECK_INT(srt_table(data, sizeof(data), 42, &count), 0);
	CHECK_INT(count, 42);
	for (size_t i = 0, at = 0; i < count; i++) {
		const uint8_t *w;
		size_t n, notes = 0;
		struct srt_event ev;
		struct srt_reader r;
		bool loops;

		CHECK_INT(srt_record_at(data, sizeof(data), at, &w, &n), 0);
		/* Those closed by FFF8 0000 loop until stopped. */
		loops = n >= 2 && w[2 * n - 4] == 0xF8 && w[2 * n - 3] == 0xFF;
		/* Only what fact S2 says the stock's tones use: one voice, FFFA/FFF8/FFF9. */
		srt_reader_init(&r, w, n);
		while (srt_next(&r, &ev) == 1 && ev.type == SRT_EV_NOTE && notes < 500) {
			CHECK(ev.kind == SRT_NOTE_TONE || ev.kind == SRT_NOTE_PAUSE);
			if (i == 4) /* tone 5: frequencies above the limit, which the stock does not play */
				CHECK(ev.kind != SRT_NOTE_TONE || ev.freq[0] >= SRT_FREQ_LIMIT);
			notes++;
		}
		if (!loops)
			CHECK_INT(srt_next(&r, &ev), 0); /* an end: the tone is well-formed */
		CHECK(notes > 0);
		total += notes;
		at += 8 + n * 2;

		/* Every tone plays through the player: those closed by FFF8 loop until stopped (their
		 * last words are FFF8 0000), the others end normally within their lengths. */
		uint32_t last = (uint32_t)n * 10000u * 60u / 13u + 1000u;

		memset(&f, 0, sizeof(f));
		CHECK_INT(srt_player_start(&p, w, n, &route, i == 4 ? &count_out : &fake_out, &f), 0);
		for (uint32_t t = 0; t < last && p.active; t++)
			srt_player_clock(&p, t, 64);
		CHECK_INT(p.active, loops);
		if (!loops)
			CHECK_INT(f.end, SRT_END_DONE);
		if (i == 4)
			CHECK_INT(f.ring, 0);
		srt_player_stop(&p);
		CHECK_INT(f.ended, 1);
	}
	CHECK(total > 200);
}

#define NOTE (996 * 44100 / 1000) /* a note of 1000 ms: 216 of the stock's ticks */

/* Zero crossings upwards, and the peak, of such a note. */
static void measure(struct srt_render *r, unsigned int *hz, int *peak) {
	static int16_t pcm[NOTE];
	size_t n = 0, got;

	while (n < NOTE && (got = srt_render(r, pcm + n, NOTE - n)) > 0)
		n += got;
	*hz = 0;
	*peak = 0;
	for (size_t i = 1; i < n; i++) {
		*hz += pcm[i - 1] < 0 && pcm[i] >= 0;
		if (abs(pcm[i]) > *peak)
			*peak = abs(pcm[i]);
	}
}

static void test_render(void) {
	static const uint16_t tone[] = {440, 1000, SRT_NOTHING, 1000, 1000, 1000, 4500, 1000};
	static const uint16_t endless[] = {SRT_MARKER, 0, 500, 3000, SRT_NOTHING, 4000, SRT_LOOP, 0};
	static const uint16_t empty[] = {SRT_LOOP, 0};
	const uint8_t *w = (const uint8_t *)tone;
	struct srt_render r;
	unsigned int hz;
	int peak, quiet;
	int16_t pcm[64];

	srt_render_init(&r, w, 8, 44100);
	measure(&r, &hz, &peak);
	CHECK(hz >= 437 && hz <= 440 && peak > 8000 && peak < 20000);
	measure(&r, &hz, &quiet);
	CHECK(hz == 0 && quiet == 0);
	measure(&r, &hz, &peak);
	CHECK(hz >= 994 && hz <= 998 && peak > 8000 && peak < 20000);
	measure(&r, &hz, &peak); /* above the limit: silent, as the stock's ringer */
	CHECK(hz == 0 && peak == 0);
	CHECK_INT(srt_render(&r, pcm, 64), 0);
	CHECK_INT(srt_render_length(w, 8), 4 * 996);
	CHECK_INT(srt_render_seek(&r, 2500), 2 * 996);
	measure(&r, &hz, &peak);
	CHECK(hz >= 994 && hz <= 998);
	CHECK_INT(srt_render_seek(&r, 0), 0);
	CHECK_INT(srt_render_seek(&r, 99999), 4 * 996);
	CHECK_INT(srt_render(&r, pcm, 64), 0);

	/* An endless one ends with the pass that reaches SRT_ENDLESS_MS. */
	uint32_t ms = srt_render_length((const uint8_t *)endless, 8);
	CHECK(ms >= SRT_ENDLESS_MS && ms <= SRT_ENDLESS_MS + 6996 && ms % 6996 == 0);
	CHECK_INT(srt_render_length((const uint8_t *)empty, 2), 0);

	/* Passes of commands alone, as many as an event may follow, before each of the shortest notes. */
	static uint16_t loop[16384];
	size_t at = 0;
	loop[at++] = SRT_MARKER;
	loop[at++] = 0;
	while (at < 16380) {
		loop[at++] = SRT_DROP_LOOP;
		loop[at++] = 0;
	}
	loop[at++] = 1000;
	loop[at++] = 1;
	loop[at++] = SRT_REPEAT;
	loop[at++] = 0xFFFF;
	ms = srt_render_length((const uint8_t *)loop, at);
	CHECK(ms >= 4 * 100 && ms <= 4 * 200);
	srt_render_init(&r, (const uint8_t *)loop, at, 8000);
	CHECK_INT(srt_render_seek(&r, SRT_RENDER_MAX_MS), ms);
	CHECK(r.reader.commands <= SRT_RENDER_MAX_COMMANDS + at);
	CHECK_INT(srt_render(&r, pcm, 64), 0);

	/* Whatever the words are, it ends within its limit and stays inside the buffer. */
	unsigned int seed = 1;
	for (int round = 0; round < 300; round++) {
		uint16_t junk[40];

		for (size_t i = 0; i < 40; i++) {
			seed = seed * 1103515245u + 12345u;
			junk[i] = (uint16_t)(seed >> 16 & 3 ? seed >> 18 : 0xFFF0u + (seed >> 18) % 16u);
		}
		CHECK(srt_render_length((const uint8_t *)junk, 40) <= SRT_RENDER_MAX_MS);
		srt_render_init(&r, (const uint8_t *)junk, 40, 8000);
		for (int i = 0; i < 200 && srt_render(&r, pcm, 64) > 0; i++)
			;
	}
}

int main(void) {
	test_reader_notes();
	test_reader_errors();
	test_reader_commands();
	test_records();
	test_player_ringer();
	test_player_rise_vibra();
	test_stock_table();
	test_render();
	return check_result("test_srt");
}
