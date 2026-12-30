/* SPDX-License-Identifier: MIT */
/*
 * audiod's player (doc/audiod.md): the tracks, the PCM ring and the decode and output threads.
 * The bus service (service.c) and the host tools drive it; the output is a set of callbacks, the
 * DSP on the phone (out_dsp.c) and a buffer or a WAV file on the host.
 *
 * Functions return 0 or a negative errno and may be called from any one thread at a time (the
 * service thread).
 */
#ifndef FW89_AUDIOD_PLAYER_H
#define FW89_AUDIOD_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <midi/midi.h>

#include "audiod/audiod.h"
#include "audiod/decoder.h"
#include "audiod/pipeline.h"
#include "cache.h"

#define PLAYER_REPORT_MS 10000u
#define PLAYER_HISTORY   72 /* frames: player_out_ops.history */

/* How playback went since the last report (player_out_ops.report). */
struct player_levels {
	uint32_t ms;
	uint32_t ring_ms;   /* the lowest level of the PCM or job queue once it had been half full,
	                     * UINT32_MAX: it hasn't */
	uint32_t shorts;    /* blocks the decoder was too late for */
	uint32_t short_ms;  /* the silence in them */
	uint32_t read_ms;   /* the longest read of a block of the file */
	uint16_t peak;      /* of the PCM before the volume, by samples; 0 with direct output */
	uint8_t volume;     /* 0 .. AUDIOD_VOLUME_MAX */
	uint8_t output;     /* AUDIOD_OUT_* */
	bool direct;
};

struct player_voice {
	unsigned int level;  /* 1 to AUDIOD_CALL_VOLUME_MAX */
	unsigned int output; /* AUDIOD_OUT_* */
	bool muted;          /* the microphone */
};

/* A tone of notes (doc/hw/srt.md), for the ringer or the DSP's tone generator. */
struct player_tone {
	const uint16_t *words; /* an SRT stream, that stays; NULL: the stock's */
	size_t n;
	uint16_t number; /* in the stock's table, from 1 */
	uint8_t target; /* enum srt_target */
	/* To the DSP. In a connected call its output and level count instead. */
	uint8_t output; /* AUDIOD_OUT_* */
	uint8_t step; /* the volume's; of a call's tone the level, 1 to AUDIOD_CALL_VOLUME_MAX */
	bool call;    /* a call's own: also while one is connected, and before the music goes on */
	bool endless; /* goes on when the call's route changes */
};

struct player_out_ops {
	/* Optional digital-only route. Zero level means mute. */
	uint16_t (*digital_gain)(unsigned level, uint16_t analog_trim);
	audiod_fir_fn fir;
	/* Resample with the short filter (audiod_resampler_init_short()). */
	bool short_filter;
	/* Starts stereo output at rate on output at PMIC step. */
	int (*start)(void *ctx, unsigned int rate, unsigned int output, unsigned int step);
	/* Samples (both channels) per write; the output thread writes exactly this many. */
	size_t (*block)(void *ctx);
	/* Blocks while the output's queue is full. */
	int (*write)(void *ctx, const int16_t *samples, size_t n);
	int (*volume)(void *ctx, unsigned int step);
	int (*stop)(void *ctx);
	/* A queue deep enough that a late output thread isn't heard (NULL: write() returns when the
	 * sound is nearly out). queued(): the samples written that haven't gone to the DSP.
	 * take_back() takes up to max of them back, the newest first, in whole blocks, and returns how
	 * many. live(): before start(), whether the stream needs a short delay instead (a video, a
	 * game, a beep alone). back_max: the most take_back() can return. */
	size_t (*queued)(void *ctx);
	uint32_t (*ahead_ms)(void *ctx); /* or NULL: written and not heard yet, a headset's buffer included */
	bool (*full)(void *ctx); /* or NULL: a write would wait for a headset's radio */
	size_t (*take_back)(void *ctx, size_t max);
	void (*live)(void *ctx, bool on);
	size_t back_max;
	/* Every PLAYER_REPORT_MS while it plays, and before stop(). */
	void (*report)(void *ctx, const struct player_levels *lv);
	/* The DSP synth (lib/midi frames; NULL midi_bank: no MIDI). volume() also sets its level.
	 * midi_bank is called once, at the first MIDI track, on a low-priority thread of its own. */
	int (*midi_bank)(void *ctx, struct midi_bank *bank);
	int (*midi_start)(void *ctx, unsigned int output, unsigned int step, const uint16_t *frame);
	int (*midi_write)(void *ctx, const uint16_t *frame);
	int (*midi_stop)(void *ctx);
	/* Optional: the synth's level for outputs with few volume steps (SGOLD's), the
	 * step and the Q15 gain audiod would apply to PCM. Called before midi_start and with each
	 * volume change, without the lock. */
	int (*midi_gain)(void *ctx, unsigned int output, unsigned int step, uint16_t gain_q15);
	/* An exclusive, connected call, or what changed about it; level 0 ends it. A route that fails
	 * to open (-errno) is tried once more. */
	int (*voice)(void *ctx, const struct player_voice *v);
	unsigned int call_levels; /* how many a call's volume has; 0: AUDIOD_CALL_VOLUME_MAX */
	/* The phone's own key click (the stock's PMIC key-click generator); NULL: the software beep.
	 * Called from the output thread, without the lock. */
	int (*key_click)(void *ctx);
	/* Starts a tone, or stops it (NULL). tone_active(): it still plays; when it doesn't, the
	 * player stops it, to close its route. Called from the output thread, without the lock. */
	int (*tone)(void *ctx, const struct player_tone *tone);
	bool (*tone_active)(void *ctx);
	/* The stock's tone n, from 1, as an SRT file in memory that stays; -ENOENT after the last. The
	 * ones that make no sound are left out. NULL: there are none. */
	int (*stock_tone)(unsigned int n, const uint8_t **data, size_t *size);
	/* Direct output (doc/mp3-dsp.md "Direct output"); NULL direct_granule: none. Called from
	 * the output thread without the lock. After start(): the DSP synthesizes and plays the
	 * granules of a track with channels (1 or 2) itself, at Q15 gain (32768: unity). A granule
	 * waits while the DSP's queue is full; cookie is the player's (dsp_mp3_granule()). An error
	 * sets *sent to the granule's frames that were queued before it. */
	bool direct_flac;
	int (*direct_eq)(const struct audiod_eq *eq);
	int (*direct_start)(void *ctx, unsigned int channels, uint16_t gain);
	int (*direct_granule)(void *ctx, const struct dec_direct_granule *g, unsigned int *cookie,
	        unsigned int *sent);
	int (*direct_gain)(void *ctx, uint16_t gain);
	/* Whether granules can go to the DSP now; while not, tracks take the ARM path. direct_end
	 * moves the running stream to write() without stopping it (dsp_pcm_direct_end()). */
	bool (*direct_ready)(void *ctx);
	int (*direct_end)(void *ctx);
	/* Takes back the frames of the last granules that a wireless sink hasn't been sent; the
	 * track goes on with them on the ARM after a stop() (NULL: none). Called with the lock. */
	size_t (*direct_left)(void *ctx);
	/* Before that stream's first write(): the PLAYER_HISTORY frames that went out before it, for
	 * filters that reach back (NULL: none). */
	void (*history)(void *ctx, const int16_t *pcm);
	/* The microphone (NULL: none): capture_start() at rate, the headset's for AUDIOD_OUT_HEADSET,
	 * capture_read() waits up to timeout_ms for one block and its time (CLOCK_MONOTONIC µs;
	 * -ETIMEDOUT), capture_stop() ends it. The output thread calls them, without the lock, while
	 * nothing plays. */
	int (*capture_start)(void *ctx, unsigned int rate, unsigned int output);
	int (*capture_read)(void *ctx, int16_t *pcm, size_t cap, uint64_t *t_us, unsigned int timeout_ms);
	int (*capture_stop)(void *ctx);
	size_t stack; /* the output thread's; 0: AUDIOD_STACK_OTHER */
	void (*aac_source)(unsigned rate, unsigned bitrate);
	unsigned (*aac_limit)(void);
	unsigned (*preferred_rate)(void);
	/* Start wireless PCM only. Never fall back to a local output if the link went away. */
	int (*wireless_start)(void *ctx, unsigned rate);
	/* With on, the output is the phone's own although a wireless sink is connected. Called while
	 * nothing plays. */
	void (*local)(void *ctx, bool on);
	/* Optional: what starts from now on rings, a ringtone or an alarm, or no longer does. Called while
	 * nothing plays. */
	void (*ringing)(void *ctx, bool on);
	unsigned int fixed_rate; /* 0 selects the closest supported output rate. */
	bool mono; /* Mix before resampling when the output cannot use stereo. */
};

/* Called from the player's threads, without its lock held. */
typedef void (*player_event_fn)(void *arg, uint16_t type, const struct audiod_msg *m, size_t len);

struct player_config {
	const struct player_out_ops *out;
	void *out_ctx;
	bool (*sink_returns)(bool started); /* as struct audiod_config */
	/* Gain of each PMIC step in tenths of a dB, per output (see audiod_volume_map). */
	int16_t step_db10[2][AUDIOD_STEPS + 1];
	unsigned int ring_ms;      /* PCM ring at 48 kHz, 0: 2000 */
	size_t cache_block;        /* 0: 8 KiB */
	unsigned int cache_blocks; /* 0: 32 */
	bool priorities;           /* run the threads at AUDIOD_PRIO_* */
	bool offline; /* the output waits for PCM instead of filling in silence (host renders) */
	player_event_fn event;
	void *event_arg;
};

struct player_stats {
	uint32_t underruns;      /* output blocks short of PCM while playing */
	uint32_t underrun_ms;    /* silence they added */
	uint32_t blocks;         /* output blocks written */
	uint32_t ring_min_ms;    /* lowest ring level seen while playing, since the last reset */
	uint32_t taken_back;     /* output frames taken back for a pause, a seek, a volume */
	uint32_t decode_us;      /* time in the decoder, resampler and ring writes */
	uint32_t output_us;      /* time in EQ, beep mix and gain */
	uint64_t decoded_frames; /* source frames decoded */
	uint64_t output_frames;  /* frames sent to the output */
	uint64_t direct_frames;  /* frames the DSP synthesized and played itself (direct output) */
	uint32_t events_dropped; /* events the full queue dropped (oldest STATE first) */
	struct acache_stats cache;
};

struct player;

int player_create(const struct player_config *cfg, struct player **out);
void player_destroy(struct player *p);

/* slot 0: replaces the current track and starts at arg ms (playing if play, else paused).
 * slot 1: preload the next track only if the current track matches arg (0 for any). */
int player_open(
        struct player *p, unsigned int slot, const char *path, uint32_t arg, bool play);
/* A feed (audiod/feed.h) as the current track; its stream starts at start_ms, which the
 * position counts from. The track holds a reference. */
struct audiod_feed;
int player_open_feed(struct player *p, struct audiod_feed *feed, uint32_t start_ms, bool play);
int player_play(struct player *p);
int player_pause(struct player *p);
int player_stop(struct player *p);
/* The phone goes off: ends a recording and waits a moment for its reader to let go of it. */
void player_capture_off(struct player *p);
/* A connected call has the audio path, on this output; its level is player_set_call_volume()'s. */
void player_voice(struct player *p, bool active, unsigned int output, bool muted);
/* The calls' own level, 1 to the output's call_levels. */
int player_set_call_volume(struct player *p, unsigned int level);
/* Captures the microphone into c (audiod/capture.h; the player holds a reference) while
 * nothing plays: -EBUSY while a capture runs, -ENOTSUP without a microphone. */
struct audiod_capture;
int player_capture(struct player *p, struct audiod_capture *c);
/* Stops c and waits for its microphone to turn off (at most 500 ms). A call can also end it
 * with -EINTR when player_voice() takes the path. */
void player_capture_stop(struct player *p, struct audiod_capture *c);
bool player_capturing(struct player *p);
/* Cancel the successor only if track is still the one being heard. */
int player_cancel_next(struct player *p, uint32_t track);
int player_seek(struct player *p, uint32_t ms);
/* level 0 .. AUDIOD_VOLUME_MAX */
int player_set_volume(struct player *p, unsigned int level);
int player_set_eq(struct player *p, unsigned int preset, const int8_t gains[AUDIOD_EQ_BANDS]);
int player_set_output(struct player *p, unsigned int output);
int player_beep(struct player *p, unsigned int id);
/* One round of a built-in ringtone (enum audiod_ring_tone). */
int player_ring_tone(struct player *p, unsigned int tone);
/* Ends the beep or tone that sounds. */
void player_beep_stop(struct player *p);
/* tone: AUDIOD_REQ_TONE's value (AUDIOD_TONE()). */
int player_tone(struct player *p, uint32_t tone);
/* A stock SRT tone: AUDIOD_SRT()'s value; 0 stops it. */
int player_srt(struct player *p, uint32_t value);
/* A call's tone (call_tone.h) in the place of any other, or its end (NULL). */
int player_call_tone(struct player *p, const struct player_tone *tone);

/* MIDI data as the current track (Java's players); the player keeps a copy. loops 0 or 1: once,
 * -1: for ever. level 0-100 scales the synth (VolumeControl), under the media volume. */
struct player_midi {
	uint32_t start_ms;
	bool play;
	int loops;
	unsigned int level;
};
int player_open_midi(struct player *p, const uint8_t *data, size_t len,
        const struct player_midi *opt);
/* The level of the current MIDI track, 0-100; -ENOENT without one. */
int player_midi_level(struct player *p, unsigned int level);
void player_status(struct player *p, struct audiod_status *st);
/* The path of the current track (empty without one). */
void player_path(struct player *p, char *buf, size_t cap);
void player_get_stats(struct player *p, struct player_stats *st);
void player_reset_stats(struct player *p);
/* Test hook on the reader thread (cache.h). */
void player_set_read_hook(struct player *p, acache_hook hook, void *arg);
/* Waits until the player is idle: stopped or paused with nothing left to do, or the end of the
 * track reached. For the host tools; -ETIMEDOUT after timeout_ms. */
int player_wait_idle(struct player *p, int timeout_ms);

#endif
