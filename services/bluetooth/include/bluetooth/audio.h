/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One stereo PCM producer, clocked at the negotiated rate. */
unsigned bt_audio_rate(void);
size_t bt_audio_block_words(void);
int bt_audio_write(const int16_t *samples, size_t words);
/* A write of any kind would have to wait for the radio. */
bool bt_audio_full(void);

/* Install before starting Bluetooth. Called on the radio thread, once per press. */
enum bt_media_key {
	BT_VOLUME_UP = 0x41, BT_VOLUME_DOWN, BT_PLAY = 0x44, BT_STOP, BT_PAUSE,
	BT_NEXT = 0x4b, BT_PREVIOUS
};
void bt_media_handler(int (*send)(enum bt_media_key));
/* Remote volume changes in the player's 0..20 range, on the same thread. */
void bt_volume_handler(int (*send)(unsigned level));

/* What plays, for a sink that shows it. */
struct bt_song {
	const char *title, *artist, *album, *genre; /* UTF-8, "" where unknown */
	uint32_t duration_ms;                       /* 0: unknown */
	uint32_t place, songs;                      /* from 1, in the queue; 0: unknown */
};
struct bt_songs {
	unsigned (*count)(void); /* changes with the song and with what is known of it */
	/* false: nothing plays, or nothing is known yet. The strings stay until the next call. */
	bool (*now)(struct bt_song *out);
};
/* Asked on the radio thread. */
void bt_song_handler(const struct bt_songs *songs);

/* Received stereo PCM on the radio thread. Zero rate ends the feed. */
void bt_speaker_handler(int (*write)(unsigned rate, const int16_t *pcm, size_t frames));

/* Zero unless the active stream accepts SBC. */
unsigned bt_sbc_rate(void);
/* Zero unless an MPEG-4 LC VBR stream is available. */
unsigned bt_aac_limit(void);
void bt_aac_source(unsigned rate, unsigned bitrate);
uint16_t bt_audio_gain(unsigned level, uint16_t digital);
int bt_audio_write_aac(const uint8_t *data, size_t bytes, unsigned level);
/* Each group of 256 words holds both subband planes of one SBC frame. */
int bt_audio_write_bands(const int16_t *bands, size_t words);
/* The SBC analysis reaches this many frames back. Before PCM that goes on with a song whose sound
 * so far was written as subbands: the stereo frames before it. */
#define BT_AUDIO_HISTORY 72
void bt_audio_history(const int16_t *pcm);
