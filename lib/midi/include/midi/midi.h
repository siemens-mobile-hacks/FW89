/* SPDX-License-Identifier: MIT */
/*
 * lib/midi (doc/audiod.md "MIDI"): Standard MIDI Files, MMAPI tone sequences, and the records the
 * DSP's wavetable synth takes (doc/hw/dsp-midi.md). POSIX only; nothing here talks to the DSP.
 *
 * The player turns a file into frames: 4 lanes of 64 words, one lane per 5 ms slot, which the
 * platform hands to the DSP every 20 ms.
 */
#ifndef FW89_MIDI_MIDI_H
#define FW89_MIDI_MIDI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIDI_FILE_MAX   (256u * 1024u)
#define MIDI_TRACKS_MAX 32
#define MIDI_TITLE_MAX  64

/* --- Standard MIDI Files ------------------------------------------------------------------- */

struct midi_track {
	const uint8_t *p, *end;
	uint32_t tick; /* of the next event */
	uint8_t status;
	bool done;
};

struct midi_file {
	const uint8_t *data;
	size_t len;
	uint16_t format, n_tracks, division; /* division: ticks per quarter note */
	struct midi_track tracks[MIDI_TRACKS_MAX];
	uint32_t tempo; /* microseconds per quarter note */
	uint32_t base_tick;
	uint64_t base_us;
};

enum midi_kind {
	MIDI_EV_CHANNEL = 0, /* status, d1, d2 */
	MIDI_EV_META = 1,    /* status = the meta type; data, len */
	MIDI_EV_SYSEX = 2,   /* data, len (without F0/F7) */
};

#define MIDI_META_TITLE 0x03
#define MIDI_META_END   0x2F
#define MIDI_META_TEMPO 0x51

struct midi_event {
	uint64_t us;
	uint8_t kind; /* enum midi_kind */
	uint8_t status, d1, d2;
	uint8_t track;
	const uint8_t *data;
	uint32_t len;
};

/* Checks the header and finds the tracks; data must stay valid while f is used. -EINVAL for
 * a file that isn't an SMF or is damaged before its first track, -ENOTSUP for SMPTE time or
 * format 2, -EFBIG above MIDI_FILE_MAX. */
int midi_open(struct midi_file *f, const uint8_t *data, size_t len);
void midi_rewind(struct midi_file *f);
/* The next event in time order (tracks merged): 1, or 0 after the last. A damaged track ends
 * where the damage starts. */
int midi_next(struct midi_file *f, struct midi_event *ev);

struct midi_info {
	uint32_t duration_ms;
	uint16_t format, n_tracks;
	char title[MIDI_TITLE_MAX]; /* the first track's name, bytes as in the file; "" if none */
};

int midi_info(const uint8_t *data, size_t len, struct midi_info *info);
/* The data starts like an SMF ("MThd"). */
bool midi_is_smf(const uint8_t *data, size_t len);

/* --- MMAPI tone sequences (javax.microedition.media.control.ToneControl) --------------------- */

/* An SMF (format 0) that plays the tone sequence; *out is malloc'ed. -EINVAL for a malformed
 * sequence, -E2BIG if it unrolls beyond MIDI_FILE_MAX. */
int midi_from_tones(const uint8_t *seq, size_t len, uint8_t **out, size_t *out_len);
/* One SMF note: key 0-127 for ms at volume 0-100 (Manager.playTone). */
int midi_from_note(unsigned int key, unsigned int ms, unsigned int volume, uint8_t **out,
        size_t *out_len);

/* --- The DSP synth's records ------------------------------------------------------------------ */

#define MIDI_VOICES       64 /* the most of any synth */
#define MIDI_LANES        4
#define MIDI_LANE_WORDS   64
#define MIDI_FRAME_WORDS  (MIDI_LANES * MIDI_LANE_WORDS)
#define MIDI_SLOT_US      5000u
#define MIDI_FRAME_US     (MIDI_LANES * MIDI_SLOT_US)
#define MIDI_LANE_EMPTY   0xB800u
#define MIDI_QUEUE_WORDS  4096u
#define MIDI_BANK_INDEX   0x900u /* index words before the zones (doc/hw/dsp-midi.md fact 2) */
#define MIDI_ZONE_WORDS   7u
#define MIDI_ALT_THRESHOLD 0x22u /* the DSP's answer after the wave download (fact 4) */

/* The SGOLD 0602 synth (doc/hw/sgold-s66-dsp.md "Stock MIDI"): its own records and bank. */
#define MIDI_VOICES_0602        40
#define MIDI_LANE_EMPTY_0602    0xC4CCu
#define MIDI_BANK_INDEX_0602    0x600u
#define MIDI_ALT_THRESHOLD_0602 0x21u

enum midi_bank_kind {
	MIDI_BANK_0801 = 0, /* SGOLD2 (EL71, S75, S68) */
	MIDI_BANK_0602 = 1, /* SGOLD (S65, S66) */
};

/* The instrument table: the index words, then the zones. Only the ARM reads it. */
struct midi_bank {
	const uint16_t *table;
	size_t words;
	uint8_t kind; /* enum midi_bank_kind: which synth takes the records */
};

/* The lane word for "nothing in this slot" of the bank's synth. */
uint16_t midi_lane_empty(const struct midi_bank *bank);

struct midi_voice {
	uint8_t ch, key, vel;
	uint8_t play; /* the key the synth plays: a drum zone's own */
	bool on;   /* keyed on, no key-off sent */
	bool used; /* has been keyed on since the reset */
	bool drum;
	bool held; /* released while the sustain pedal is down */
	uint16_t zone; /* word index of its zone in the table */
	uint32_t stamp; /* when it was keyed on, or off */
};

struct midi_channel {
	uint8_t program, volume, expression, pan, mod;
	uint8_t bank_msb, rpn_msb, rpn_lsb;
	uint8_t range, range_cents; /* pitch bend range */
	uint16_t bend;
	bool drum, sustain;
};

/* Beeps and tones over a song (midi_synth_tone): a channel of their own after the file's 16,
 * the Ocarina program (GM 80, a near-sine). */
#define MIDI_TONE_CHANNEL 16
#define MIDI_TONE_PROGRAM 79

struct midi_synth {
	struct midi_bank bank;
	struct midi_voice voices[MIDI_VOICES];
	struct midi_channel channels[MIDI_TONE_CHANNEL + 1];
	uint8_t tone_key; /* the tone channel's sounding key, 0xFF for none */
	uint8_t master; /* 0-127, scales every level (Java's VolumeControl) */
	uint32_t clock;
	bool silent; /* events change the state but queue nothing (seeking) */
	uint16_t queue[MIDI_QUEUE_WORDS];
	uint32_t head, tail; /* words, free-running */
	uint32_t dropped;    /* groups that didn't fit in the queue */
};

void midi_synth_init(struct midi_synth *s, const struct midi_bank *bank);
/* Back to the start-up state: controllers, programs, voices, empty queue. Keeps master. */
void midi_synth_reset(struct midi_synth *s);
void midi_synth_event(struct midi_synth *s, const struct midi_event *ev);
/* master 0-127; volume records for the sounding voices. */
void midi_synth_set_master(struct midi_synth *s, uint8_t master);
/* Key-offs for every sounding voice. */
void midi_synth_notes_off(struct midi_synth *s);
/* The tone channel's note nearest freq Hz (the key, then a bend within the semitone) at velocity
 * 1-127, replacing the one that sounds; freq or velocity 0 only ends it. */
void midi_synth_tone(struct midi_synth *s, unsigned int freq, uint8_t velocity);
bool midi_synth_pending(const struct midi_synth *s);
/* One slot's lane from the queue: whole records up to 64 words, the first word of the last
 * sub-command marked with bit 15; midi_lane_empty() when nothing is queued. Unused words are 0. */
void midi_synth_lane(struct midi_synth *s, uint16_t lane[MIDI_LANE_WORDS]);
/* The voices-off frame the stock sends five times before it stops (fact 17). */
void midi_voices_off_frame(uint16_t frame[MIDI_FRAME_WORDS]);

/* --- Player: a file through the synth, frame by frame -------------------------------------- */

struct midi_tone {
	uint16_t freq; /* Hz, 0: a rest */
	uint16_t ms;
};

#define MIDI_TONE_PARTS 4

struct midi_player {
	struct midi_file file;
	struct midi_synth synth;
	struct midi_event ev;
	bool have_ev, file_done;
	struct midi_tone tones[MIDI_TONE_PARTS]; /* midi_player_tones' parts */
	uint8_t tone_n, tone_next, tone_velocity;
	int64_t tone_end; /* the slot the current part ends at */
	int64_t slot;    /* slots rendered */
	int64_t origin;  /* the slot of the file's time 0 */
	uint64_t end_us;  /* the last event's time */
	uint64_t skip_us; /* the first note's time: the silence before it isn't played */
	uint64_t lead_us; /* the file time at origin */
	int loops;       /* plays left, -1 for ever */
};

int midi_player_open(struct midi_player *p, const uint8_t *data, size_t len,
        const struct midi_bank *bank);
/* The next 4 slots. Returns false once the file has played and the queue is empty (the frame is
 * then all midi_lane_empty()); with loops left the file starts again instead. */
bool midi_player_frame(struct midi_player *p, uint16_t frame[MIDI_FRAME_WORDS]);
/* Restarts at ms: the controllers and programs up to there apply, notes held over it don't. */
void midi_player_seek(struct midi_player *p, uint32_t ms);
uint32_t midi_player_position_ms(const struct midi_player *p);
/* Up to MIDI_TONE_PARTS parts on the tone channel from the next slot on, one after the other, in
 * 5 ms steps; they replace the parts still to play. A beep or tone over the song. */
void midi_player_tones(struct midi_player *p, const struct midi_tone *parts, unsigned int n,
        uint8_t velocity);

/* --- ARM synth: a file to mono PCM, for phones without FW89's DSP synth (pcm.c) ------------- */

#define MIDI_PCM_VOICES 24

struct midi_pcm_voice {
	uint8_t stage, ch, key, vel, tone, noise_mix, mratio2;
	bool drum, held, sweep;
	uint32_t phase, mphase, inc, mdepth, attack, decay, release, age, ticks;
	int32_t env, sustain, amp;
};

struct midi_pcm_channel {
	uint8_t program, volume, expression, range;
	uint16_t bend, rpn;
	bool drum, sustain;
};

struct midi_pcm {
	struct midi_file file;
	struct midi_event ev;
	bool have_ev, file_done;
	uint32_t rate, tail, ages, noise;
	uint64_t frame;
	uint8_t master;
	struct midi_pcm_channel channels[16];
	struct midi_pcm_voice voices[MIDI_PCM_VOICES];
};

/* rate 8000-48000 Hz. Errors as midi_open(), -EINVAL for the rate. */
int midi_pcm_open(struct midi_pcm *p, const uint8_t *data, size_t len, uint32_t rate);
/* Up to frames mono samples; fewer only at the end (the notes' release tails included). */
size_t midi_pcm_render(struct midi_pcm *p, int16_t *out, size_t frames);
void midi_pcm_seek(struct midi_pcm *p, uint32_t ms);
uint32_t midi_pcm_position_ms(const struct midi_pcm *p);

#ifdef __cplusplus
}
#endif

#endif
