/* SPDX-License-Identifier: MIT */
/*
 * Sound: requests to the audio service (audiod, doc/audiod.md) and its playback state. Playback
 * goes on whatever the UI does; the state arrives as FW89_EV_PLAYBACK events (fw89/bus.h).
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

#define FW89_VOLUME_MAX 15 /* the UI's volume steps (doc/ui/README.md, "Sound") */

enum fw89_play_state {
	FW89_PLAY_STOPPED,
	FW89_PLAY_PLAYING,
	FW89_PLAY_PAUSED
};

enum fw89_eq {
	FW89_EQ_FLAT,
	FW89_EQ_BASS,
	FW89_EQ_TREBLE,
	FW89_EQ_VOCAL,
	FW89_EQ_ROCK,
	FW89_EQ_CUSTOM, /* the user's band gains (not settable through the SDK yet) */
	FW89_EQ_POP,
	FW89_EQ_JAZZ,
	FW89_EQ_CLASSICAL,
	FW89_EQ_COUNT,
};

enum fw89_beep {
	FW89_BEEP_KEY,
	FW89_BEEP_CONFIRM,
	FW89_BEEP_ERROR,
	FW89_BEEP_WARNING
};

#define FW89_STRUCT_V_PLAYBACK 1
struct fw89_playback {
	uint8_t state;  /* enum fw89_play_state */
	uint8_t volume; /* 0 .. FW89_VOLUME_MAX */
	uint8_t eq;     /* enum fw89_eq */
	bool headset;   /* the output is the headset */
	uint32_t track; /* changes with every track opened */
	uint32_t position_ms;
	uint32_t duration_ms; /* 0 when unknown */
	int32_t error;        /* the last error of the track (negative errno), or 0 */
};

/* Opens path (stopping what played) at start_ms, and plays it if play. */
int fw89_audio_open(const char *path, uint32_t start_ms, bool play);
int fw89_audio_play(void);
int fw89_audio_pause(void);
int fw89_audio_stop(void);
int fw89_audio_seek(uint32_t ms);
/* The current state; returns 0 or -ENOSYS (then only volume is filled in). A file that didn't open
   leaves track 0 or the track before it, with error set until a later track opens. */
int fw89_audio_state(struct fw89_playback *out);
/* The state as of the last event the UI received: never waits for audiod. */
int fw89_audio_state_cached(struct fw89_playback *out);

/* Volume 0 .. FW89_VOLUME_MAX; set returns 0 even without audiod (the level is kept). */
int fw89_audio_set_volume(unsigned level);
unsigned fw89_audio_volume(void);
int fw89_audio_set_eq(int eq);
/* A system sound; mixed over playback. Sent without waiting for audiod: 0, or -ERANGE. */
int fw89_audio_beep(int beep);

/*
 * The microphone (doc/audiod.md "Capture"): 16-bit mono PCM at FW89_CAPTURE_RATE_WIDE, the most
 * the microphone's converter gives, or FW89_CAPTURE_RATE, in blocks of 20 ms, each with the time
 * the phone saw it (CLOCK_MONOTONIC, µs). Capturing stops playback, and nothing plays until it
 * stops. start: -EBUSY in a call or while another capture runs, -ENOTSUP for another rate or on a
 * phone without a microphone path, -ENOSYS without the audio service. The ring holds buffer_ms of
 * sound; a reader that falls further behind loses the newest blocks (counted by dropped, visible
 * as a jump in the times).
 *
 * read waits up to timeout_ms (negative: for ever) for the next block, at most cap samples
 * (FW89_CAPTURE_BLOCK_MAX fits any): the samples, 0 after the timeout, -EPIPE once stopped,
 * -EINTR when a call took the audio path, -ESHUTDOWN when the phone is being switched off (save, then
 * stop), another negative errno when the microphone failed.
 * stop ends the capture and frees it; call it after every successful start.
 */
#define FW89_CAPTURE_RATE      8000
#define FW89_CAPTURE_RATE_WIDE 16000 /* SDK 0.77; -ENOTSUP before */
#define FW89_CAPTURE_BLOCK_MAX 320
typedef struct fw89_capture fw89_capture;
int fw89_audio_capture_start(unsigned rate, unsigned buffer_ms, fw89_capture **out);
long fw89_audio_capture_read(
        fw89_capture *c, int16_t *pcm, size_t cap, uint64_t *t_us, int timeout_ms);
uint32_t fw89_audio_capture_dropped(fw89_capture *c);
int fw89_audio_capture_stop(fw89_capture *c);

/*
 * One block of a mono IMA ADPCM WAV file, a quarter of the PCM's size (SDK 0.73): from
 * FW89_IMA_SAMPLES samples, FW89_IMA_BLOCK bytes in Microsoft's layout (WAVE format 0x11, block
 * align FW89_IMA_BLOCK), which Music plays. *state is 0 for a file's first block and goes on to
 * the next one. Any thread.
 */
#define FW89_IMA_BLOCK   256
#define FW89_IMA_SAMPLES 505
void fw89_ima_encode(int *state, const int16_t *pcm, uint8_t *out);

/* Streaming playback (SDK 0.103). Serialize all calls per stream. The samples are
 * signed 16-bit, mono or interleaved stereo. A frame has one sample per
 * channel. Opening buffers audio locally. Playback replaces the current
 * track once buffered, or on a draining close for shorter sounds.
 * A write that starts playback and a draining close can block while
 * audiod accepts the track. Errors are negative errno values. */
typedef struct fw89_pcm fw89_pcm;
int fw89_pcm_open(unsigned rate, unsigned channels, fw89_pcm **out);
/* Frames accepted, possibly fewer than requested. Zero when full.
 * Samples are copied before return. An interrupted feed returns -EPIPE.
 * A zero-frame write with NULL samples checks for errors without queuing
 * data. Close the handle after a playback error. */
int fw89_pcm_write(fw89_pcm *stream, const int16_t *samples, size_t frames);
/* Snapshots of writable frames and unread frames, respectively.
 * Queued excludes decoded audio and is zero during initial buffering. */
size_t fw89_pcm_room(fw89_pcm *stream);
size_t fw89_pcm_queued(fw89_pcm *stream);
/* Close exactly once per successful open. The handle is invalid even on
 * error. Drain lets queued audio finish asynchronously. Otherwise discard
 * unread samples. Audio already sent to the device may still play. */
int fw89_pcm_close(fw89_pcm *stream, bool drain);

/* Request a sine tone, replacing the current beep or tone, without waiting
 * for playback. Hz 1..16383, duration 1..4095 ms, level 1..FW89_VOLUME_MAX. */
int fw89_audio_tone(unsigned hz, unsigned ms, unsigned level);
