/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* One stereo PCM producer, clocked at the negotiated rate. */
unsigned bt_audio_rate(void);
size_t bt_audio_block_words(void);
int bt_audio_write(const int16_t *samples, size_t words);
