/* SPDX-License-Identifier: MIT */
/* lib/midi: SMF reading, the synth's records and scheduling, tone sequences. The bank here is
 * made up for the test; the record formulas are doc/hw/dsp-midi.md facts 8-15. */
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "midi/midi.h"

/* --- A small SMF writer ------------------------------------------------------------------- */

struct smf {
	uint8_t b[4096];
	size_t n, track;
};

static void put(struct smf *s, const void *p, size_t n) {
	memcpy(s->b + s->n, p, n);
	s->n += n;
}

static void begin(struct smf *s, unsigned int format, unsigned int tracks, unsigned int division) {
	const uint8_t h[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, (uint8_t)format, 0, (uint8_t)tracks,
	        (uint8_t)(division >> 8), (uint8_t)division};

	s->n = 0;
	put(s, h, sizeof(h));
}

static void track(struct smf *s) {
	put(s, "MTrk\0\0\0\0", 8);
	s->track = s->n;
}

static void end_track(struct smf *s) {
	uint32_t len = (uint32_t)(s->n - s->track);

	s->b[s->track - 4] = (uint8_t)(len >> 24);
	s->b[s->track - 3] = (uint8_t)(len >> 16);
	s->b[s->track - 2] = (uint8_t)(len >> 8);
	s->b[s->track - 1] = (uint8_t)len;
}

static void ev(struct smf *s, uint32_t delta, const uint8_t *d, size_t n) {
	uint8_t v[4];
	int k = 0;

	v[3] = delta & 0x7F;
	for (delta >>= 7; delta; delta >>= 7)
		v[2 - k++] = 0x80 | (delta & 0x7F);
	put(s, &v[3 - k], (size_t)k + 1);
	put(s, d, n);
}

#define EV(s, delta, ...)                                       \
	do {                                                        \
		const uint8_t d_[] = {__VA_ARGS__};                     \
		ev(s, delta, d_, sizeof(d_));                           \
	} while (0)

/* --- SMF ------------------------------------------------------------------------------------ */

static void test_smf(void) {
	struct smf s;
	struct midi_file f;
	struct midi_event e;
	struct midi_info info;

	/* Format 1: a tempo track with a name and a tempo change, a note track with running status. */
	begin(&s, 1, 2, 480);
	track(&s);
	EV(&s, 0, 0xFF, 0x03, 5, 'T', 'u', 'n', 'e', ' ');
	EV(&s, 480, 0xFF, 0x51, 3, 0x03, 0xD0, 0x90); /* 250 ms per quarter from 0.5 s */
	EV(&s, 0, 0xFF, 0x2F, 0);
	end_track(&s);
	track(&s);
	EV(&s, 0, 0x92, 60, 100);
	EV(&s, 480, 60, 0);  /* running status, at 0.5 s */
	EV(&s, 480, 62, 90); /* at 0.75 s */
	EV(&s, 960, 0x82, 62, 0);
	EV(&s, 0, 0xFF, 0x2F, 0);
	end_track(&s);

	/* In a RIFF file, as the stock finds it. */
	static uint8_t riff[sizeof(s.b) + 20];
	memcpy(riff, "RIFF\0\0\0\0RMIDdata", 16);
	memcpy(riff + 20, s.b, s.n);
	CHECK(midi_is_smf(riff, s.n + 20) && !midi_is_smf(riff, 30));
	CHECK_INT(midi_open(&f, riff, s.n + 20), 0);
	CHECK_INT(f.n_tracks, 2);
	CHECK_INT(midi_open(&f, s.b, s.n), 0);
	CHECK_INT(f.format, 1);
	CHECK_INT(f.n_tracks, 2);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.kind, MIDI_EV_META);
	CHECK_INT(e.status, MIDI_META_TITLE);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.status, 0x92);
	CHECK_INT(e.d1, 60);
	CHECK_INT(e.us, 0);
	CHECK_INT(midi_next(&f, &e), 1); /* at the same tick track 0 comes first */
	CHECK_INT(e.status, MIDI_META_TEMPO);
	CHECK_INT(e.us, 500000);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.status, MIDI_META_END);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.status, 0x92);
	CHECK_INT(e.d2, 0);
	CHECK_INT(e.us, 500000);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.d1, 62);
	CHECK_INT(e.us, 750000);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.status, 0x82);
	CHECK_INT(e.us, 1250000);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(midi_next(&f, &e), 0);
	midi_rewind(&f);
	CHECK_INT(midi_next(&f, &e), 1);
	CHECK_INT(e.status, MIDI_META_TITLE);

	CHECK_INT(midi_info(s.b, s.n, &info), 0);
	CHECK_STR(info.title, "Tune");
	CHECK_INT(info.duration_ms, 1250);

	/* A track cut short ends where the damage starts. */
	CHECK_INT(midi_open(&f, s.b, s.n - 6), 0);
	unsigned int n = 0;

	while (midi_next(&f, &e) > 0)
		n++;
	CHECK(n >= 5 && n < 8);

	/* Refusals. */
	s.b[12] = 0xE7; /* SMPTE */
	CHECK_INT(midi_open(&f, s.b, s.n), -ENOTSUP);
	s.b[12] = 0x01;
	s.b[9] = 2;
	CHECK_INT(midi_open(&f, s.b, s.n), -ENOTSUP);
	CHECK_INT(midi_open(&f, (const uint8_t *)"RIFF0000WAVEfmt ", 16), -EINVAL);
	CHECK(!midi_is_smf(s.b, 10));
}

/* --- The synth ------------------------------------------------------------------------------ */

static uint16_t table[MIDI_BANK_INDEX + 4 * MIDI_ZONE_WORDS];

/* Program 0: zone A up to key 59, zone B above. Drum key 36: zone D. */
static void make_bank(struct midi_bank *bank) {
	static const uint16_t zones[4][MIDI_ZONE_WORDS] = {
	        {0x3B00, 0x4015, 0x2203, 0x1111, 0x2222, 0x3333, 0xE001}, /* A: type 2 */
	        {0x7F00, 0x0007, 0x3456, 0x4444, 0x5555, 0x6666, 0x2007}, /* B: type 0 */
	        {0x001E, 0x2003, 0x0120, 0x0101, 0x0202, 0x0303, 0x0000}, /* D: type 1, plays 30 */
	        {0x7F00, 0x6001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000},
	};

	memset(table, 0, sizeof(table));
	for (unsigned int i = 0; i < 4; i++)
		memcpy(&table[MIDI_BANK_INDEX + i * MIDI_ZONE_WORDS], zones[i], sizeof(zones[i]));
	table[0] = MIDI_BANK_INDEX;
	table[1] = MIDI_BANK_INDEX + MIDI_ZONE_WORDS;
	table[0x300 + 36 * 6] = MIDI_BANK_INDEX + 2 * MIDI_ZONE_WORDS;
	*bank = (struct midi_bank){.table = table, .words = sizeof(table) / sizeof(table[0])};
}

static void chan(struct midi_synth *s, uint8_t status, uint8_t d1, uint8_t d2) {
	struct midi_event e = {.kind = MIDI_EV_CHANNEL, .status = status, .d1 = d1, .d2 = d2};

	midi_synth_event(s, &e);
}

static int lane_is(const uint16_t *lane, const uint16_t *want, size_t n) {
	for (size_t i = 0; i < n; i++)
		if (lane[i] != want[i]) {
			fprintf(stderr, "  word %zu: %04X, expected %04X\n", i, lane[i], want[i]);
			return 0;
		}
	for (size_t i = n; i < MIDI_LANE_WORDS; i++)
		if (lane[i])
			return 0;
	return 1;
}

static void test_synth(void) {
	static struct midi_synth s;
	struct midi_bank bank;
	uint16_t lane[MIDI_LANE_WORDS];

	make_bank(&bank);
	midi_synth_init(&s, &bank);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], MIDI_LANE_EMPTY);

	/* Note 60 (C4) velocity 100: zone B, voice 0. Level: (100 * 100 + 126) / 127 = 79 -> 25. */
	chan(&s, 0x90, 60, 100);
	static const uint16_t on60[] = {0x0B80, 0x1935, 0x5650, 0x0406, 0x4444, 0x5555, 0x6666,
	        0x2007, 0x0040, 0x9800, 0x5650, 0x0053, 0x0071};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, on60, 13));

	/* Note 48 velocity 127 on channel 1: zone A (type 2), voice 1, octave 3, panned left. */
	chan(&s, 0xB1, 10, 0);
	chan(&s, 0x91, 48, 127);
	static const uint16_t on48[] = {0x0A81, 0x5C21, 0x564D, 0x0203, 0x1111, 0x2222, 0x3333,
	        0xE001, 0x0000, 0x9801, 0x564C, 0x0012, 0x0077};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, on48, 13));

	/* Bend up a semitone (range 2): C#4. */
	chan(&s, 0xE0, 0, 0x60);
	static const uint16_t bend[] = {0x9800, 365 << 6 | 4 << 2, 0x0053, 0x0071};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, bend, 4));

	/* CC7 50: a volume record, (100 * 50 + 126) / 127 = 40 -> 18. CC10 on channel 1: pan. */
	chan(&s, 0xB0, 7, 50);
	chan(&s, 0xB1, 10, 127);
	static const uint16_t vol_pan[] = {0x1000, 0x1201, 0xA801, 0x027F};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, vol_pan, 4));

	/* Key-offs are bare voice numbers; an unknown note does nothing. */
	chan(&s, 0x80, 60, 0);
	chan(&s, 0x80, 61, 0);
	chan(&s, 0x91, 48, 0);
	static const uint16_t offs[] = {0x0000, 0x8001};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, offs, 2));

	/* The next note takes the voice free longest: voice 2, never used. */
	chan(&s, 0x90, 64, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0] & 0x3F, 2);

	/* Drums: a key-on only, the zone's key (30), a fixed pan; no key-off. */
	chan(&s, 0x99, 36, 100);
	chan(&s, 0x89, 36, 0);
	chan(&s, 0x99, 99, 100); /* outside 27-87 */
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x8000 | 0x0800 | 3 << 7 | 3);
	CHECK_INT(lane[2] >> 2 & 0xF, 1);                  /* octave of key 30 */
	CHECK_INT(lane[2] >> 6, 488);                      /* key 30 is F#1 */
	CHECK_INT(lane[8], 64);
	CHECK_INT(lane[9], 0);

	/* A full lane takes whole note-ons only: 4 of 13 words, then the next lane. */
	midi_synth_reset(&s);
	for (unsigned int k = 0; k < 6; k++)
		chan(&s, 0x90, (uint8_t)(70 + k), 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x0B80);
	CHECK_INT(lane[13 * 3 + 9], 0x9803);
	CHECK_INT(lane[52], 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x0B84);
	CHECK(!midi_synth_pending(&s));

	/* 64 voices: the 65th note takes the one keyed on first. */
	midi_synth_reset(&s);
	for (unsigned int k = 0; k < 65; k++) {
		chan(&s, (uint8_t)(0x90 | (k / 60)), (uint8_t)(k % 60 + 60), 100);
		while (midi_synth_pending(&s))
			midi_synth_lane(&s, lane);
	}
	CHECK_INT(lane[0] & 0x3F, 0);

	/* CC121 resets expression, bend and modulation: volume and pitch records. */
	midi_synth_reset(&s);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	chan(&s, 0xB0, 1, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x9800);
	CHECK_INT(lane[3], 0x31);
	chan(&s, 0xB0, 121, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x1000);
	CHECK_INT(lane[2], 0x9800);
	CHECK_INT(lane[5], 0x71);
	chan(&s, 0xB0, 123, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x8000);

	/* Modulation off sends nothing. Sustain: damp records for the idle voices (program 0), and
	 * the key-off waits for the pedal's release. */
	midi_synth_reset(&s);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	chan(&s, 0xB0, 1, 100);
	midi_synth_lane(&s, lane);
	chan(&s, 0xB0, 1, 0);
	CHECK(!midi_synth_pending(&s));
	chan(&s, 0xB0, 64, 127);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x2001);
	CHECK_INT(lane[62], 0xA03F);
	chan(&s, 0x80, 60, 0);
	CHECK(!midi_synth_pending(&s));
	chan(&s, 0xB0, 64, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x8000);

	/* The voices-off frame: lanes 0 and 1. */
	uint16_t frame[MIDI_FRAME_WORDS];

	midi_voices_off_frame(frame);
	CHECK_INT(frame[0], 0x2000);
	CHECK_INT(frame[1], 0);
	CHECK_INT(frame[62], 0x207C);
	CHECK_INT(frame[64], 0x2080);
	CHECK_INT(frame[76], 0x2098);
	CHECK_INT(frame[78], 0xA0A0);
	CHECK_INT(frame[80], 0);
	CHECK_INT(frame[128], MIDI_LANE_EMPTY);
	CHECK_INT(frame[192], MIDI_LANE_EMPTY);
}

/* --- The 0602 synth ------------------------------------------------------------------------- */

static uint16_t table_0602[MIDI_BANK_INDEX_0602 + 4 * MIDI_ZONE_WORDS];

/* The same zones as make_bank's behind the 0602's shorter index. */
static void make_bank_0602(struct midi_bank *bank) {
	struct midi_bank b;

	make_bank(&b);
	memset(table_0602, 0, sizeof(table_0602));
	memcpy(&table_0602[MIDI_BANK_INDEX_0602], &table[MIDI_BANK_INDEX], 4 * MIDI_ZONE_WORDS * 2);
	table_0602[0] = MIDI_BANK_INDEX_0602;
	table_0602[1] = MIDI_BANK_INDEX_0602 + MIDI_ZONE_WORDS;
	table_0602[0x300 + 36 * 6] = MIDI_BANK_INDEX_0602 + 2 * MIDI_ZONE_WORDS;
	*bank = (struct midi_bank){.table = table_0602,
	        .words = sizeof(table_0602) / sizeof(table_0602[0]), .kind = MIDI_BANK_0602};
}

static void send(struct midi_synth *s, const uint8_t *d, uint32_t n) {
	const struct midi_event ev = {.kind = MIDI_EV_SYSEX, .status = 0xF0, .data = d, .len = n};

	midi_synth_event(s, &ev);
}

/* The drums' pans, a song's own volume and its SP-MIDI table, as the stock (dsp-midi.md facts 11
 * and 16). */
static void test_song_setup(void) {
	static struct midi_synth s;
	static const uint8_t loud[] = {0x7F, 0x7F, 4, 1, 0, 64, 0xF7};
	static const uint8_t mip[] = {0x7F, 0x7F, 0x0B, 1, 9, 20, 0, 64, 1, 65, 0xF7};
	static const uint8_t falling[] = {0x7F, 0x7F, 0x0B, 1, 1, 20, 0, 10, 0xF7};
	uint8_t pans[MIDI_DRUM_PANS] = {[1] = 20};
	struct midi_bank bank;
	uint16_t lane[MIDI_LANE_WORDS];

	make_bank(&bank);
	bank.drum_pans = pans;
	midi_synth_init(&s, &bank);
	chan(&s, 0x99, 36, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[8], 20);
	chan(&s, 0xB9, 10, 100); /* the song's own wins */
	chan(&s, 0x99, 36, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[8], 100);

	/* Half the volume: records for what sounds, and the next notes; not for a beep. */
	midi_synth_reset(&s);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	const uint16_t full = lane[1] >> 8 & 0x1F;
	send(&s, loud, sizeof(loud));
	midi_synth_lane(&s, lane);
	const uint16_t half = lane[1] >> 8 & 0x1F;
	CHECK(full == 25 && half > 10 && half < full);
	memcpy(&table[MIDI_TONE_PROGRAM * 6], table, 6 * sizeof(table[0]));
	midi_synth_tone(&s, 440, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[1] >> 8 & 0x1F, 25);
	send(&s, loud, 5); /* cut off: nothing */
	CHECK(!midi_synth_pending(&s));

	/* 65 voices with channel 1: it and the channels the table leaves out are silent. */
	midi_synth_reset(&s);
	send(&s, mip, sizeof(mip));
	chan(&s, 0x91, 60, 100);
	chan(&s, 0x92, 60, 100);
	CHECK(!midi_synth_pending(&s));
	chan(&s, 0x90, 60, 100);
	CHECK(midi_synth_pending(&s));
	midi_synth_lane(&s, lane);
	send(&s, falling, sizeof(falling)); /* not a table: the old one stays */
	chan(&s, 0x91, 60, 100);
	CHECK(!midi_synth_pending(&s));
	midi_synth_loop(&s);
	midi_synth_lane(&s, lane);
	chan(&s, 0x91, 60, 100);
	CHECK(midi_synth_pending(&s));
}

static void test_synth_0602(void) {
	static struct midi_synth s;
	struct midi_bank bank;
	uint16_t lane[MIDI_LANE_WORDS];

	make_bank_0602(&bank);
	midi_synth_init(&s, &bank);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], MIDI_LANE_EMPTY_0602);
	CHECK_INT(midi_lane_empty(&bank), MIDI_LANE_EMPTY_0602);

	/* Note 60 velocity 100: zone B, voice 0, level 25 over word 1, the unbent pitch, words 2-6. */
	chan(&s, 0x90, 60, 100);
	static const uint16_t on60[] = {0x9401, 0x1907, 345 << 6 | 4 << 2, 0x3456, 0x4444, 0x5555,
	        0x6666, 0x2007};
	midi_synth_lane(&s, lane);
	CHECK(lane_is(lane, on60, 8));

	/* A second voice in the same lane: only the last record's sub-command is marked. */
	chan(&s, 0x90, 48, 100);
	chan(&s, 0x90, 62, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x1405);
	CHECK_INT(lane[8], 0x9409);

	/* Bend up a semitone (range 2) on the three voices: 83/1000 octave (the stock's rounding),
	 * ratio 1.059, fnum 345 -> 365, octave 4; zone B's word 2 bits, the modulation byte (off:
	 * 0xFF) and word 6's top bits. The last record is marked. */
	chan(&s, 0xE0, 0, 0x60);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x3401);
	CHECK_INT(lane[1] >> 6, 365);
	CHECK_INT(lane[1] >> 2 & 0xF, 4);
	CHECK_INT(lane[2], (0x3456 & 0xF0) | 0x3456 >> 12 | (0x001E & 0xF0) << 8); /* word 7: D's first */
	CHECK_INT(lane[3], 0xFF << 4 | 0x2007 >> 13);
	CHECK_INT(lane[8] & 0x8000, 0x8000);

	/* Down an octave and a bit (range 12, full bend): the octave folds down. */
	chan(&s, 0xB0, 101, 0);
	chan(&s, 0xB0, 100, 0);
	chan(&s, 0xB0, 6, 12);
	chan(&s, 0xE0, 0, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x3401);
	CHECK_INT(lane[1] >> 2 & 0xF, 3);
	CHECK_INT(lane[1] >> 6, 345);

	/* CC7: volume records 0x2401; CC10: nothing (the synth is mono). */
	midi_synth_reset(&s);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	chan(&s, 0xB0, 7, 50);
	chan(&s, 0xB0, 10, 0);
	midi_synth_lane(&s, lane);
	static const uint16_t vol[] = {0xA401, 0x1201};
	CHECK(lane_is(lane, vol, 2));

	/* Key-off 0x0401; sustain damps with 0x4401. */
	chan(&s, 0x80, 60, 0);
	midi_synth_lane(&s, lane);
	static const uint16_t off[] = {0x8401};
	CHECK(lane_is(lane, off, 1));

	/* Drums: the zone's key (30), no key-off, and the voice stays busy until the note-off. */
	midi_synth_reset(&s);
	chan(&s, 0x99, 36, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x9401);
	CHECK_INT(lane[2], 488 << 6 | 1 << 2);
	CHECK_INT(lane[8], 0);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x9405);
	chan(&s, 0x89, 36, 0);
	CHECK(!midi_synth_pending(&s));

	/* 40 voices: the 41st note takes the one keyed on first. */
	midi_synth_reset(&s);
	for (unsigned int k = 0; k < 41; k++) {
		chan(&s, (uint8_t)(0x90 | (k / 40)), (uint8_t)(k % 40 + 60), 100);
		while (midi_synth_pending(&s))
			midi_synth_lane(&s, lane);
	}
	CHECK_INT(lane[0] & 0x7FFF, 0x1401);

	/* The tone channel: A4 is key 69 unbent (no pitch record), 530 Hz is C5 (key 72) bent up
	 * 22 cents, with a pitch record; a new tone ends the old one; 0 Hz only ends it. */
	table_0602[MIDI_TONE_PROGRAM * 6] = MIDI_BANK_INDEX_0602 + MIDI_ZONE_WORDS;
	midi_synth_reset(&s);
	midi_synth_tone(&s, 440, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x9401);
	CHECK_INT(lane[2] >> 2 & 0xF, 4);
	CHECK_INT(lane[8], 0);
	midi_synth_tone(&s, 530, 100);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x0401);
	CHECK_INT(lane[1], 0x1405);
	CHECK_INT(lane[3], 345 << 6 | 5 << 2);
	CHECK_INT(lane[9], 0xB405);
	CHECK(lane[10] >> 6 > 345 && lane[10] >> 6 < 366);
	midi_synth_tone(&s, 0, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x8405);
	CHECK(!midi_synth_pending(&s));

	/* All Sound Off: a key-on at level 0 for each sounding voice. */
	midi_synth_reset(&s);
	chan(&s, 0x90, 60, 100);
	midi_synth_lane(&s, lane);
	chan(&s, 0xB0, 120, 0);
	midi_synth_lane(&s, lane);
	CHECK_INT(lane[0], 0x9401);
	CHECK_INT(lane[1], 0x0007);
}

/* --- The player ----------------------------------------------------------------------------- */

/* A beep's parts over a song: each from its slot (10 ms: two slots), the last ended after it. */
static void test_player_tones(void) {
	static struct midi_player p;
	struct midi_bank bank;
	struct smf s;
	uint16_t frame[MIDI_FRAME_WORDS];
	static const struct midi_tone parts[] = {{880, 10}, {1320, 10}};

	make_bank_0602(&bank);
	table_0602[MIDI_TONE_PROGRAM * 6] = MIDI_BANK_INDEX_0602 + MIDI_ZONE_WORDS;
	begin(&s, 0, 1, 480);
	track(&s);
	EV(&s, 0, 0x90, 60, 100);
	EV(&s, 1920, 0x80, 60, 0);
	EV(&s, 0, 0xFF, 0x2F, 0);
	end_track(&s);
	CHECK_INT(midi_player_open(&p, s.b, s.n, &bank), 0);
	CHECK(midi_player_frame(&p, frame));
	CHECK_INT(frame[0], 0x9401);
	midi_player_tones(&p, parts, 2, 100);
	CHECK(midi_player_frame(&p, frame));
	CHECK_INT(frame[0], 0x9405);                       /* 880 Hz: key 81, voice 1 */
	CHECK_INT(frame[MIDI_LANE_WORDS], MIDI_LANE_EMPTY_0602);
	CHECK_INT(frame[2 * MIDI_LANE_WORDS], 0x0405);     /* its key-off, then 1320 Hz */
	CHECK_INT(frame[2 * MIDI_LANE_WORDS + 1] & 0x7FFF, 0x1409);
	CHECK_INT(frame[3 * MIDI_LANE_WORDS], MIDI_LANE_EMPTY_0602);
	CHECK(midi_player_frame(&p, frame));
	CHECK_INT(frame[0], 0x8409);
	CHECK(midi_player_frame(&p, frame));
	CHECK_INT(frame[0], MIDI_LANE_EMPTY_0602);
}

/* Voices with a key-on and no key-off after the frame. */
static uint64_t keyed(uint64_t on, const uint16_t frame[MIDI_FRAME_WORDS]) {
	for (unsigned int k = 0; k < MIDI_LANES; k++) {
		const uint16_t *w = &frame[k * MIDI_LANE_WORDS], *end = w + MIDI_LANE_WORDS;

		if (w[0] == MIDI_LANE_EMPTY)
			continue;
		for (bool last = false; !last && w < end;) {
			unsigned int op = (w[0] >> 11) & 7;

			last = w[0] & 0x8000;
			if (op == 1)
				on |= 1ull << (w[0] & 63);
			else if (op == 0)
				on &= ~(1ull << (w[0] & 63));
			w += op == 1 ? 9 : op == 3 ? 4 : op == 2 || op == 5 ? 2 : 1;
		}
	}
	return on;
}

/* At a loop the song's sounding notes end, and a tone over it plays on for its own length. */
static void test_player_loop_notes(void) {
	static struct midi_player p;
	static const struct midi_tone tone = {880, 200};
	struct midi_bank bank;
	struct smf s;
	uint16_t frame[MIDI_FRAME_WORDS];
	uint64_t on = 0;

	make_bank(&bank);
	table[10 * 6] = table[MIDI_TONE_PROGRAM * 6] = MIDI_BANK_INDEX + MIDI_ZONE_WORDS;
	/* 500 ms with a note held by the pedal and one without a note-off. */
	begin(&s, 0, 1, 480);
	track(&s);
	EV(&s, 0, 0xC0, 10); /* the pedal damps only pianos' idle voices */
	EV(&s, 0, 0xB0, 64, 127);
	EV(&s, 0, 0x90, 60, 100);
	EV(&s, 0, 0x90, 64, 100);
	EV(&s, 240, 0x80, 60, 0);
	EV(&s, 240, 0xFF, 0x2F, 0);
	end_track(&s);
	CHECK_INT(midi_player_open(&p, s.b, s.n, &bank), 0);
	p.loops = -1;
	for (unsigned int i = 0; i < 200; i++) {
		if (i == 20) /* 400 ms */
			midi_player_tones(&p, &tone, 1, 100);
		CHECK(midi_player_frame(&p, frame));
		on = keyed(on, frame);
		int want = i >= 20 && i < 30 ? 3 : 2;

		if (__builtin_popcountll(on) != want) {
			fprintf(stderr, "frame %u: voices %llx, expected %d\n", i, (unsigned long long)on, want);
			failures++;
			break;
		}
	}
}

static void test_player(void) {
	static struct midi_player p;
	struct midi_bank bank;
	struct smf s;
	uint16_t frame[MIDI_FRAME_WORDS];

	make_bank(&bank);
	/* 480 per quarter at 500 ms: notes at 0 and 0.25 s, the end at 0.5 s. */
	begin(&s, 0, 1, 480);
	track(&s);
	EV(&s, 0, 0x90, 60, 100);
	EV(&s, 240, 0x80, 60, 0);
	EV(&s, 0, 0x90, 62, 100);
	EV(&s, 240, 0x80, 62, 0);
	EV(&s, 0, 0xFF, 0x2F, 0);
	end_track(&s);

	CHECK_INT(midi_player_open(&p, s.b, s.n, &bank), 0);
	unsigned int frames = 0, records = 0, key_offs = 0;
	int first_off = -1;

	while (midi_player_frame(&p, frame) && frames < 100) {
		for (unsigned int k = 0; k < MIDI_LANES; k++) {
			const uint16_t *l = &frame[k * MIDI_LANE_WORDS];

			if (l[0] == MIDI_LANE_EMPTY)
				continue;
			records++;
			if ((l[0] & 0x7800) == 0 && first_off < 0) {
				first_off = (int)(frames * MIDI_LANES + k);
				key_offs++;
			}
		}
		frames++;
	}
	CHECK_INT(first_off, 50); /* slot 50 = 250 ms */
	CHECK_INT(records, 3);    /* on, off + on, off */
	CHECK_INT(frames, 26);    /* slots 0-100, then one empty frame */
	CHECK_INT(midi_player_position_ms(&p), 540); /* the empty frame counts */
	CHECK_INT(key_offs, 1);

	/* Seek to 0.3 s: the second note has started before, so nothing until its key-off. */
	midi_player_seek(&p, 300);
	CHECK_INT(midi_player_position_ms(&p), 300);
	records = 0;
	while (midi_player_frame(&p, frame))
		for (unsigned int k = 0; k < MIDI_LANES; k++)
			if (frame[k * MIDI_LANE_WORDS] != MIDI_LANE_EMPTY)
				records++;
	CHECK_INT(records, 0);

	/* Three loops: three times the records, without a stop in between. */
	CHECK_INT(midi_player_open(&p, s.b, s.n, &bank), 0);
	p.loops = 3;
	frames = records = 0;
	while (midi_player_frame(&p, frame) && frames < 1000) {
		for (unsigned int k = 0; k < MIDI_LANES; k++)
			if (frame[k * MIDI_LANE_WORDS] != MIDI_LANE_EMPTY)
				records++;
		frames++;
	}
	CHECK_INT(records, 9);
	CHECK_INT(frames, 76); /* 101 slots per play */
}

/* --- Tone sequences ------------------------------------------------------------------------- */

static void test_tones(void) {
	/* Version, tempo 30 (120 bpm), resolution 64, a block of C4 and D4 quarter notes, played
	 * twice, then volume 50, a 1/8 rest and three E4 eighths. */
	static const int8_t seq[] = {-2, 1, -3, 30, -4, 64, -5, 0, 60, 16, 62, 16, -6, 0, -7, 0,
	        -7, 0, -8, 50, -1, 8, -9, 3, 64, 8};
	uint8_t *smf = NULL;
	size_t len = 0;
	struct midi_file f;
	struct midi_event e;
	uint64_t ons[16];
	unsigned int n_on = 0, cc7 = 0;

	CHECK_INT(midi_from_tones((const uint8_t *)seq, sizeof(seq), &smf, &len), 0);
	CHECK_INT(midi_open(&f, smf, len), 0);
	while (midi_next(&f, &e) > 0) {
		if (e.kind == MIDI_EV_CHANNEL && (e.status & 0xF0) == 0x90 && e.d2 && n_on < 16)
			ons[n_on++] = e.us;
		if (e.kind == MIDI_EV_CHANNEL && e.status == 0xB0 && e.d1 == 7)
			cc7 = e.d2;
	}
	CHECK_INT(n_on, 7);
	CHECK_INT(ons[1], 500000);
	CHECK_INT(ons[3], 1500000);
	CHECK_INT(ons[4], 2250000); /* after the eighth rest */
	CHECK_INT(ons[6], 2750000);
	CHECK_INT(cc7, 63);
	free(smf);

	static const int8_t bad[][6] = {
	        {-2, 2, 60, 16, 0, 0},  /* version 2 */
	        {-2, 1, -7, 5, 0, 0},   /* undefined block */
	        {-2, 1, 60, 0, 0, 0},   /* zero length */
	        {-2, 1, -6, 0, 60, 8},  /* block end outside a block */
	};
	for (unsigned int i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		CHECK_INT(midi_from_tones((const uint8_t *)bad[i], bad[i][4] ? 6 : 4, &smf, &len), -EINVAL);

	/* A block that plays itself stops at the depth limit. */
	static const int8_t loop[] = {-2, 1, -5, 1, -7, 1, -6, 1, -7, 1};
	CHECK_INT(midi_from_tones((const uint8_t *)loop, sizeof(loop), &smf, &len), -EINVAL);

	CHECK_INT(midi_from_note(69, 300, 100, &smf, &len), 0);
	CHECK_INT(midi_open(&f, smf, len), 0);
	n_on = 0;
	while (midi_next(&f, &e) > 0)
		if (e.kind == MIDI_EV_CHANNEL && (e.status & 0xF0) == 0x80) {
			CHECK_INT(e.us, 300000);
			n_on++;
		}
	CHECK_INT(n_on, 1);
	free(smf);
}

int main(void) {
	test_smf();
	test_synth();
	test_song_setup();
	test_synth_0602();
	test_player_tones();
	test_player();
	test_player_loop_notes();
	test_tones();
	return check_result("test_midi");
}
