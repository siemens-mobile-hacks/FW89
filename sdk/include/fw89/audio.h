/* SPDX-License-Identifier: MIT */
/*
 * Sound: requests to the audio service (audiod, doc/audiod.md) and its playback state. Playback
 * goes on whatever the UI does; the state arrives as FW89_EVENT_PLAYBACK events (fw89/bus.h).
 * fw89/media.h plays the library through a queue; these calls control the audio service
 * directly (a single file, pause, seek, volume, EQ).
 *
 * Without the audio service (host tests) every request returns -ENOSYS, except the volume level,
 * which the SDK keeps.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_VOLUME_MAX 15 /* the UI's volume steps (doc/ui/README.md, "Sound") */

enum fw89_playback_state {
	FW89_PLAYBACK_STOPPED,
	FW89_PLAYBACK_PLAYING,
	FW89_PLAYBACK_PAUSED
};

enum fw89_equalizer {
	FW89_EQUALIZER_FLAT,
	FW89_EQUALIZER_BASS,
	FW89_EQUALIZER_TREBLE,
	FW89_EQUALIZER_VOCAL,
	FW89_EQUALIZER_ROCK,
	FW89_EQUALIZER_CUSTOM, /* the user's band gains (not settable through the SDK yet) */
	FW89_EQUALIZER_POP,
	FW89_EQUALIZER_JAZZ,
	FW89_EQUALIZER_CLASSICAL,
	FW89_EQUALIZER_COUNT,
};

enum fw89_system_sound {
	FW89_SYSTEM_SOUND_KEY,
	FW89_SYSTEM_SOUND_CONFIRM,
	FW89_SYSTEM_SOUND_ERROR,
	FW89_SYSTEM_SOUND_WARNING
};

#define FW89_STRUCT_V_PLAYBACK 1
struct fw89_playback {
	uint8_t state;  /* enum fw89_playback_state */
	uint8_t volume; /* 0 .. FW89_VOLUME_MAX */
	uint8_t equalizer;     /* enum fw89_equalizer */
	bool headset;   /* the output is the headset */
	uint32_t track_id; /* changes with every track_id opened */
	uint32_t position_ms;
	uint32_t duration_ms; /* 0 when unknown */
	int32_t error;        /* the last error of the track_id (negative errno), or 0 */
};

/* Opens path (stopping what played) at start_ms, and plays it if play. */
int fw89_audio_play_file(const char *path, uint32_t start_ms);
int fw89_audio_resume(void);
int fw89_audio_pause(void);
int fw89_audio_stop(void);
int fw89_audio_seek(uint32_t ms);
/* The current state; returns 0 or -ENOSYS (then only volume is filled in). A file that didn't open
   leaves track 0 or the track before it, with error set until a later track opens. */
int fw89_audio_query_playback(struct fw89_playback *out);
/* The state as of the last event the UI received: never waits for audiod. */
int fw89_audio_get_playback(struct fw89_playback *out);

/* Volume 0 .. FW89_VOLUME_MAX; set returns 0 even without audiod (the level is kept). */
int fw89_audio_set_volume(unsigned level);
unsigned fw89_audio_volume(void);
int fw89_audio_set_equalizer(enum fw89_equalizer eq);
/* A system sound; mixed over playback. Sent without waiting for audiod: 0, or -ERANGE. */
int fw89_audio_play_system_sound(enum fw89_system_sound beep);

/*
 * The microphone (doc/audiod.md "Capture"): 16-bit mono PCM at FW89_MICROPHONE_RATE_16K, the most
 * the microphone's converter gives, or FW89_MICROPHONE_RATE_8K, in blocks of 20 ms, each with the time
 * the phone saw it (CLOCK_MONOTONIC, µs). Capturing stops playback, and nothing plays until it
 * stops. start: -EBUSY in a call or while another capture runs, -ENOTSUP for another rate or on a
 * phone without a microphone path, -ENOSYS without the audio service. The ring holds buffer_ms of
 * sound; a reader that falls further behind loses the newest blocks (counted by dropped, visible
 * as a jump in the times).
 *
 * read waits up to timeout_ms (negative: for ever) for the next block, at most cap samples
 * (FW89_MICROPHONE_BLOCK_MAX_SAMPLES fits any): the samples, 0 after the timeout, -EPIPE once stopped,
 * -EINTR when a call took the audio path, -ESHUTDOWN when the phone is being switched off (save, then
 * stop), another negative errno when the microphone failed.
 * stop ends the capture and frees it; call it after every successful start.
 */
#define FW89_MICROPHONE_RATE_8K      8000
#define FW89_MICROPHONE_RATE_16K 16000 /* SDK 0.77; -ENOTSUP before */
#define FW89_MICROPHONE_BLOCK_MAX_SAMPLES 320
typedef struct fw89_microphone fw89_microphone;
int fw89_microphone_start(unsigned rate, unsigned buffer_ms, fw89_microphone **out);
int fw89_microphone_read(fw89_microphone *c, int timeout_ms, uint64_t *t_us, int16_t *pcm, size_t cap);
unsigned fw89_microphone_lost_blocks(fw89_microphone *c);
int fw89_microphone_stop(fw89_microphone *c);

/*
 * One block of a mono IMA ADPCM WAV file, a quarter of the PCM's size (SDK 0.73): from
 * FW89_IMA_SAMPLES samples, FW89_IMA_BLOCK bytes in Microsoft's layout (WAVE format 0x11, block
 * align FW89_IMA_BLOCK), which Music plays. *state is 0 for a file's first block and goes on to
 * the next one. Any thread.
 */
#define FW89_IMA_BLOCK   256
#define FW89_IMA_SAMPLES 505

/* Streaming playback (SDK 0.103). Serialize all calls per stream. The samples are
 * signed 16-bit, mono or interleaved stereo. A frame has one sample per
 * channel. Opening buffers audio locally. Playback replaces the current
 * track once buffered, or on a draining close for shorter sounds.
 * A write that starts playback and a draining close can block while
 * audiod accepts the track. Errors are negative errno values. */
typedef struct fw89_audio_stream fw89_audio_stream;
int fw89_audio_stream_open(unsigned rate, unsigned channels, fw89_audio_stream **out);
/* Frames accepted, possibly fewer than requested. Zero when full.
 * Samples are copied before return. An interrupted feed returns -EPIPE.
 * A zero-frame write with NULL samples checks for errors without queuing
 * data. Close the handle after a playback error. */
int fw89_audio_stream_write(fw89_audio_stream *stream, const int16_t *samples, size_t frames);
/* Snapshots of writable frames and unread frames, respectively.
 * Queued excludes decoded audio and is zero during initial buffering. */
size_t fw89_audio_stream_writable_frames(fw89_audio_stream *stream);
size_t fw89_audio_stream_queued_frames(fw89_audio_stream *stream);
/* Close exactly once per successful open. The handle is invalid even on
 * error. Drain lets queued audio finish asynchronously. Otherwise discard
 * unread samples. Audio already sent to the device may still play. */
int fw89_audio_stream_close(fw89_audio_stream *stream);
int fw89_audio_stream_finish(fw89_audio_stream *stream);
int fw89_audio_stream_error(fw89_audio_stream *stream);
int fw89_audio_step_volume(int steps);

/* Request a sine tone, replacing the current beep or tone, without waiting
 * for playback. Hz 1..16383, duration 1..4095 ms, level 1..FW89_VOLUME_MAX. */
int fw89_audio_play_tone(unsigned hz, unsigned ms, unsigned level);

#ifdef __cplusplus
}
#endif
