/* SPDX-License-Identifier: MIT */
/*
 * Starting audiod (doc/audiod.md): init calls audiod_start() with the phone's output
 * (audiod_platform_config(), firmware only); the host tests pass their own.
 */
#ifndef FW89_AUDIOD_SERVICE_H
#define FW89_AUDIOD_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "audiod/audiod.h"
#include "audiod/pipeline.h"

#ifdef __cplusplus
extern "C" {
#endif

struct player_out_ops;

enum audiod_headset {
	AUDIOD_HEADSET_GONE,
	AUDIOD_HEADSET_IN,
	AUDIOD_HEADSET_PRESSED, /* its button is held down */
};

struct audiod_config {
	bool (*call_active)(void); /* a call is connected; NULL without telephony */
	bool (*call_live)(void);   /* there is a call, connected or not; NULL: call_active() */
	unsigned int call_volume;  /* the calls' level until the user sets one */
	/* A call tone's level, 1 .. 5, on every output while the call has no sound of its own. 0: the
	 * call's, and on the loudspeaker the tone's. */
	unsigned int call_tone_level;
	const char *settings_dir; /* NULL: FW89_VAR_SETTINGS */
	const struct player_out_ops *out;
	void *out_ctx;
	/* The wireless sink (player_out_ops.preferred_rate): told when playback starts on it, then,
	 * once it has gone, whether the user asked for that and it comes back. Playback waits for it
	 * then instead of pausing. NULL: never. Called from the output thread with its lock held. */
	bool (*sink_returns)(bool started);
	/* The media volume's level (0 .. AUDIOD_VOLUME_MAX), at the start and each time it is set. NULL:
	 * nobody. Called from audiod's thread. */
	void (*volume)(unsigned int level);
	/* As the first AUDIOD_EVT_STATE of a new state. NULL: nobody. From the player's thread. */
	void (*state)(uint32_t track, uint8_t state);
	int16_t step_db10[2][AUDIOD_STEPS + 1]; /* per output, as struct player_config */
	unsigned int ring_ms;                   /* 0: 2000 */
	bool priorities;
	/* The output an accessory selects (AUDIOD_OUT_*), or negative when unknown. NULL: always
	 * the loudspeaker. Polled every accessory_poll_ms (0: 250); a change counts after two
	 * equal readings. */
	int (*accessory)(void *ctx);
	/* While the output is the headset and accessory() read it so less than a second ago: what its
	 * own lines say, and nothing else counts then: its button changes what accessory() sees.
	 * NULL: accessory(), and no button. */
	enum audiod_headset (*headset)(void *ctx);
	void *accessory_ctx;
	unsigned int accessory_poll_ms;
};

/* Opens the bus endpoint, reads the settings and starts the threads; returns once audiod
 * serves requests. */
int audiod_start(const struct audiod_config *cfg);
/* Stops playback, saves the resume position and ends the threads. */
void audiod_stop(void);

/* Firmware: the DSP output, PMIC step gains and accessory detection (out_dsp.c). */
#ifdef FW89_DIAGNOSTICS
/* Run between tracks only, on an idle phone. */
void audiod_bench_mode(bool arm_filter, bool force_codec);
#endif
/* SRT motor note, zero stops. */
int audiod_vibrate(uint32_t ms);
int audiod_platform_config(struct audiod_config *cfg);

/* Counters for `fw89 audio` and the emulator tests. */
struct audiod_debug {
	uint32_t underruns, underrun_ms, blocks, ring_min_ms;
	uint32_t decode_us, output_us;
	uint64_t decoded_frames, output_frames;
	uint64_t direct_frames; /* played by the DSP's direct output (doc/mp3-dsp.md) */
	uint32_t cache_hits, cache_misses, cache_reads, cache_max_wait_ms, cache_ahead;
	int32_t cache_error;
	uint32_t accessory_changes;
	uint32_t events_dropped; /* player events the full queue dropped */
};
int audiod_debug_stats(struct audiod_debug *out, bool reset);

#ifdef __cplusplus
}
#endif

#endif
