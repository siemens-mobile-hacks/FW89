/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* One stereo PCM producer, clocked at the negotiated rate. */
unsigned bt_audio_rate(void);
size_t bt_audio_block_words(void);
int bt_audio_write(const int16_t *samples, size_t words);

/* Install before starting Bluetooth. Called on the radio thread, once per press. */
enum bt_media_key {
	BT_VOLUME_UP = 0x41, BT_VOLUME_DOWN, BT_PLAY = 0x44, BT_STOP, BT_PAUSE,
	BT_NEXT = 0x4b, BT_PREVIOUS
};
void bt_media_handler(int (*send)(enum bt_media_key));

/* Zero unless the active stream accepts SBC. */
unsigned bt_sbc_rate(void);
/* Each group of 256 words holds both subband planes of one SBC frame. */
int bt_audio_write_bands(const int16_t *bands, size_t words);
