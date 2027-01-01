/* SPDX-License-Identifier: MIT */
/*
 * audiod's bus API (doc/audiod.md): requests to BUS_EP_AUDIOD and the events it publishes on
 * BUS_TOPIC_PLAYBACK. Payloads are struct audiod_msg; the bus header's type says which member
 * is used. Every request gets a reply with the request's type, status 0 or a negative errno,
 * and (AUDIOD_REQ_STATUS, AUDIOD_REQ_FEED) the state.
 *
 * Paths are longer than a bus message, so a client sends a path in parts (AUDIOD_REQ_PATH) and
 * then opens it (AUDIOD_REQ_OPEN); audiod_client_open() does both.
 */
#ifndef FW89_AUDIOD_AUDIOD_H
#define FW89_AUDIOD_AUDIOD_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "bus/bus.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIOD_PATH_MAX   512 /* with the NUL, as mediad's index (MDX_PATH_MAX) */
#define AUDIOD_PART_MAX   48  /* path bytes per AUDIOD_REQ_PATH */
#define AUDIOD_CALL_VOLUME_MAX 5 /* the calls' own levels, from 1; the stock's */
#define AUDIOD_VOLUME_MAX 20  /* volume levels 0 (mute) .. 20, evenly spaced in dB */
/* The wired headset's button (doc/audiod.md, "The headset's button"). */
enum audiod_button {
	AUDIOD_BUTTON_SHORT, /* sent when it is let go */
	AUDIOD_BUTTON_HOLD,  /* sent while it is still down */
};

/* STOP's value at a switch-off: a recording ends too, with -ESHUTDOWN for its reader, which has a
 * moment to save before the answer. */
#define AUDIOD_STOP_ALL 1

#define AUDIOD_EQ_BANDS   5
#define AUDIOD_EQ_DB_MAX  12 /* band gains -12 .. +12 dB */

#ifdef FW89_RAMBOOT
#define AUDIOD_VOLUME_DEFAULT (AUDIOD_VOLUME_MAX / 2) /* RAM boot starts in the middle (doc/ramboot.md) */
#else
#define AUDIOD_VOLUME_DEFAULT (AUDIOD_VOLUME_MAX * 6 / 10)
#endif

/*
 * Message types are AUDIOD_REQ_* and AUDIOD_EVT_* in lib/bus's registry (bus/types.h):
 *   PATH (part: a piece of a path for a slot), OPEN (open: the slot's path, now or as the next
 *   track), PLAY, PAUSE, STOP (no payload, or value AUDIOD_STOP_ALL), SEEK (value: ms), VOLUME (volume), EQ (eq),
 *   BEEP (value: enum audiod_beep in bits 0-7, its level 1-AUDIOD_BEEP_LEVELS in bits 8-15, 0
 *   for the loudest), TONE (value: AUDIOD_TONE()), STATUS (no payload; the reply carries
 *   state), FOCUS (focus;
 *   calls are reserved and answered -ENOTSUP in v1), OPTIONS (options), MIDI (midi: MIDI data
 *   as the current track, doc/audiod.md "MIDI"), MIDI_LEVEL (value: 0-100, the current MIDI
 *   track's level), FEED (feed: a stream another service writes as the current track,
 *   audiod/feed.h; the reply carries the state, whose track is the feed's), SRT (value:
 *   AUDIOD_SRT(), one of the stock's SRT tones on the ringer, doc/hw/srt.md; 0 stops it),
 *   CAPTURE (capture: the microphone into a struct audiod_capture, audiod/capture.h; playback
 *   stops, and while it runs the requests that would play answer -EBUSY; -EBUSY in a call or
 *   during another capture), CAPTURE_STOP (capture: ends that capture), RING (ring: a ringtone
 *   over playback, doc/audiod.md "Ringing"), CALL (call: the loudspeaker and microphone of the
 *   call there is, connected or not; the reply carries the state; -ENOTCONN without one).
 * Events: STATE (state: on every change and every second while playing), TRACK (track: opened
 * or started gaplessly), ERROR (error), END (end: a track played to its end).
 */

enum audiod_state {
	AUDIOD_STOPPED = 0, /* nothing open, or a track open at its start position */
	AUDIOD_PLAYING = 1,
	AUDIOD_PAUSED = 2,
};

enum audiod_output {
	AUDIOD_OUT_SPEAKER = 0,
	AUDIOD_OUT_HEADSET = 1,
	AUDIOD_OUT_EARPIECE = 2, /* a call's, never playback's */
};

enum audiod_eq_preset {
	AUDIOD_EQ_FLAT = 0,
	AUDIOD_EQ_BASS = 1,
	AUDIOD_EQ_TREBLE = 2,
	AUDIOD_EQ_VOCAL = 3,
	AUDIOD_EQ_ROCK = 4,
	AUDIOD_EQ_CUSTOM = 5,
	AUDIOD_EQ_POP = 6,
	AUDIOD_EQ_JAZZ = 7,
	AUDIOD_EQ_CLASSICAL = 8,
	AUDIOD_EQ_PRESETS = 9,
};

enum audiod_beep {
	AUDIOD_BEEP_KEY = 0,
	AUDIOD_BEEP_CONFIRM = 1,
	AUDIOD_BEEP_ERROR = 2,
	AUDIOD_BEEP_WARNING = 3,
	AUDIOD_BEEP_CALL_LOST = 4,
	AUDIOD_BEEP_CALL_ALARM = 5, /* an alarm or a reminder: only in a connected call, over its sound */
	AUDIOD_BEEPS = 6,
};

/* The built-in ringtones (struct audiod_msg.ring.tone). */
enum audiod_ring_tone {
	AUDIOD_RING_CLASSIC = 0,
	AUDIOD_RING_RISE = 1,
	AUDIOD_RING_WALTZ = 2,
	AUDIOD_RING_PING = 3,
	AUDIOD_RING_NOTES = 4,
	AUDIOD_RING_ALARM = 5,
	AUDIOD_RINGS = 6,
};

/* struct audiod_msg.ring.flags */
#define AUDIOD_RING_FILE    0x01 /* the path sent for AUDIOD_SLOT_RING; tone if it can't play */
#define AUDIOD_RING_RISING  0x02 /* from the lowest level up to level */
#define AUDIOD_RING_SPEAKER 0x04 /* the loudspeaker, with a headset too, wired or wireless */
#define AUDIOD_RING_RESUME  0x08 /* with on 0: what the ringing paused goes on */

#define AUDIOD_SLOT_RING 2 /* AUDIOD_REQ_PATH's slot for the ringtone's file */

#define AUDIOD_BEEP_LEVELS 15 /* the SDK's key tones steps; each 2.5 dB below the next */

/* AUDIOD_REQ_TONE's value: one sine tone, mixed as a beep is (Java's tones: doc/java.md). The
   frequency in Hz (1 .. 16383; below half the output rate), the length in ms (1 .. 4095) and
   the level as a beep's. A tone replaces the beep or tone that plays. */
#define AUDIOD_TONE(freq, ms, level) \
	(((uint32_t)(freq) & 0x3FFFu) | ((uint32_t)(ms) & 0xFFFu) << 14 | \
	 ((uint32_t)(level) & 0xFu) << 26)
#define AUDIOD_TONE_FREQ(v)  ((v) & 0x3FFFu)
#define AUDIOD_TONE_MS(v)    ((v) >> 14 & 0xFFFu)
#define AUDIOD_TONE_LEVEL(v) ((v) >> 26 & 0xFu)

/* AUDIOD_REQ_SRT's value: one of the stock's SRT tones (doc/hw/srt.md), numbered from 1 in the
   stock's table, to the target (1 DSP, 2 DSP and ringer, 3 ringer; 0 is 3). It plays while
   nothing else does (-EBUSY over the player, the synth or a beep) and ends by itself: a tone
   closed by a loop plays until a request with 0 stops it or another playback starts. The
   synthesizer has no binding yet: a DSP target is silent. */
#define AUDIOD_SRT(tone, target) \
	(((uint32_t)(tone) & 0xFFFFu) | ((uint32_t)(target) & 0x3u) << 16)

#define AUDIOD_PAUSE_ON_UNPLUG_DEFAULT 1

/* struct audiod_status.flags, in STATUS replies only */
#define AUDIOD_FLAG_PAUSE_ON_UNPLUG 0x01
#define AUDIOD_FLAG_DIRECT          0x02 /* the DSP synthesizes and plays the track itself */
#define AUDIOD_FLAG_RINGING         0x04 /* paused by a ringtone, and goes on after it */
#define AUDIOD_FLAG_CALL_SPEAKER    0x08 /* the call is on the loudspeaker */
#define AUDIOD_FLAG_CALL_MUTED      0x10 /* the call's microphone is off */
#define AUDIOD_FLAG_BUSY            0x20 /* OPEN and PLAY get -EBUSY: a call, a ringtone or a recording */
#define AUDIOD_FLAG_NO_MIDI         0x40 /* OPEN of a MIDI file gets -EBUSY: any recording */

/* Who wants the output. The player and beeps share it (beeps duck the player); a call will take
 * it from both. */
enum audiod_focus {
	AUDIOD_FOCUS_PLAYER = 0,
	AUDIOD_FOCUS_BEEP = 1,
	AUDIOD_FOCUS_CALL = 2, /* reserved */
};

/* Where an error happened (struct audiod_msg.error.where). */
enum audiod_where {
	AUDIOD_AT_OPEN = 1,   /* probing or opening the decoder */
	AUDIOD_AT_DECODE = 2, /* the decoder failed mid-track; the track ends there */
	AUDIOD_AT_OUTPUT = 3, /* the DSP refused to start or stopped asking for blocks */
	AUDIOD_AT_READ = 4,   /* the file couldn't be read */
};

/* What failed, independent of the playback state when the UI receives the event. */
enum audiod_error_source {
	AUDIOD_ERROR_FILE = 1, /* opening or decoding the current file, including MIDI files */
	AUDIOD_ERROR_PRELOAD,  /* preparing a possible next track */
	AUDIOD_ERROR_FEED,     /* audio supplied by the video player */
	AUDIOD_ERROR_MIDI,     /* MIDI supplied in memory by a MIDlet */
	AUDIOD_ERROR_OUTPUT,
};

/* A path of this and a number is one of the stock's own tones, from the phone's flash. */
#define AUDIOD_STOCK_TONE "stock:"

struct audiod_status {
	uint8_t state;  /* enum audiod_state */
	uint8_t output; /* enum audiod_output */
	uint8_t volume; /* 0 .. AUDIOD_VOLUME_MAX */
	uint8_t eq;     /* enum audiod_eq_preset */
	uint8_t format; /* enum tags_format of the open track, 0 without one */
	uint8_t channels;
	uint8_t has_next; /* a next track is preloaded */
	uint8_t flags;    /* AUDIOD_FLAG_* */
	uint32_t position_ms;
	uint32_t duration_ms; /* 0 when unknown */
	uint32_t track;       /* counts opened tracks; changes with every open and gapless switch */
	uint32_t sample_rate; /* of the track */
	uint32_t out_rate;    /* the DSP's: 16000, 22050, 24000, 32000, 44100 or 48000 */
	uint32_t underruns;   /* output blocks the ring couldn't fill since start-up */
	uint8_t call_volume;  /* 1 .. call_levels */
	uint8_t stock_tones;  /* AUDIOD_STOCK_TONE "1" to this number can be opened */
	uint8_t call_levels;  /* this phone's number, at most AUDIOD_CALL_VOLUME_MAX */
};

struct audiod_open {
	uint8_t slot;
	uint8_t play; /* start playing at once (slot 0) */
	uint16_t reserved;
	union {
		uint32_t start_ms;    /* slot 0: where to start */
		uint32_t after_track; /* slot 1: only after this track, 0 for unconditional */
	};
};

struct audiod_msg {
	union {
		struct {
			uint8_t slot; /* 0: the track to open now, 1: the next one, AUDIOD_SLOT_RING */
			uint8_t len;  /* bytes in data */
			uint16_t offset;
			char data[AUDIOD_PART_MAX];
		} part;
		struct audiod_open open;
		uint32_t value;
		struct {
			int8_t level; /* absolute level, or -1 to use delta */
			int8_t delta; /* relative change when level is -1 */
			uint8_t call; /* 1: the calls' level, from 1 to call_levels, or 0 for
			              the phone's default */
			uint8_t remote; /* 1: a headset's own keys, for AUDIOD_EVT_VOLUME */
		} volume;
		struct {
			uint8_t preset;                /* enum audiod_eq_preset */
			int8_t gains[AUDIOD_EQ_BANDS]; /* dB, AUDIOD_EQ_CUSTOM only (stored as the custom set)
			                                */
		} eq;
		struct {
			uint8_t focus; /* enum audiod_focus */
			uint8_t acquire;
		} focus;
		struct {
			uint8_t pause_on_unplug;
		} options;
		struct {
			/* SMF bytes in the sender's memory (one address space): audiod copies them before
			 * it replies, so the sender may free them then. */
			uint64_t data;
			uint32_t len;
			uint32_t start_ms;
			int16_t loops; /* plays, -1 for ever; 0 is once */
			uint8_t play;
			uint8_t level; /* 0-100, under the media volume */
		} midi;
		struct {
			/* A struct audiod_feed in the sender's memory (one address space): audiod takes
			 * a reference before it replies. */
			uint64_t feed;
			uint32_t start_ms; /* the media time of the stream's first sample */
			uint8_t play;
		} feed;
		struct {
			/* A struct audiod_capture in the sender's memory (one address space): audiod takes
			 * a reference before it replies. */
			uint64_t capture;
		} capture;
		struct {
			uint8_t on;    /* 0 stops the ringing */
			uint8_t tone;  /* enum audiod_ring_tone */
			uint8_t level; /* 1 .. AUDIOD_VOLUME_MAX */
			uint8_t flags; /* AUDIOD_RING_* */
			int16_t loops; /* plays; -1 until stopped */
		} ring;
		struct {
			int8_t speaker; /* 1: the loudspeaker, 0: the headset or the earpiece, -1: as it is */
			int8_t muted;   /* 1: the microphone off, 0: on, -1: as it is */
		} call;
		struct audiod_status state;
		struct {
			uint32_t track;
			uint32_t sample_rate, out_rate, bitrate, duration_ms;
			uint8_t format, channels;
			uint8_t gapless; /* started without a gap after the previous track */
		} track;
		struct {
			int32_t error; /* negative errno or DEC_ERR_* mapped to errno */
			uint8_t where;  /* enum audiod_where */
			uint8_t source; /* enum audiod_error_source */
			uint32_t track;
		} error;
		struct {
			uint32_t track;
			uint8_t next_started; /* the preloaded track follows without a gap */
		} end;
	} u;
};

static_assert(sizeof(struct audiod_msg) <= BUS_PAYLOAD_MAX, "audiod message too large");

/* EQ bands in Hz: band 0 is a low shelf and band 4 a high shelf with their corners (half the
 * gain) there, flat to within 0.5 dB below 60 Hz and above 12 kHz; bands 1-3 are peaks (Q 0.9). */
extern const uint16_t audiod_eq_freqs[AUDIOD_EQ_BANDS];
/* The presets' band gains in dB (AUDIOD_EQ_CUSTOM's entry is the default custom set). */
extern const int8_t audiod_eq_presets[AUDIOD_EQ_PRESETS][AUDIOD_EQ_BANDS];
const char *audiod_eq_name(unsigned int preset);

/* Whether OPEN takes the file for MIDI, by its name. */
bool audiod_is_midi(const char *path);

/* Client helpers: send the path in parts, then AUDIOD_REQ_OPEN; wait up to timeout_ms for each
 * reply. Returns the reply's status or a bus error. */
int audiod_client_open(struct bus *b, const char *path, unsigned int slot, uint32_t start_ms,
        int play, int timeout_ms);
/* As above, with an optional track condition for preloads. A successful slot 0
 * reply carries the status of the newly opened track. */
int audiod_client_open_slot(struct bus *b, const char *path, const struct audiod_open *open,
        struct audiod_status *status, int timeout_ms);
/* Starts ringing with path (NULL or "": the built-in tone only). */
int audiod_client_ring(struct bus *b, const char *path, unsigned int tone, unsigned int level,
        int loops, unsigned int flags, int timeout_ms);
/* A request with an optional payload, waited for; *status gets the reply if not NULL. */
int audiod_client_call(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *status, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif
