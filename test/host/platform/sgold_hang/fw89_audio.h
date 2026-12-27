/* SPDX-License-Identifier: MIT */
/* In place of the header with the stock's data: the sizes, and nothing in it. */
#pragma once

#include <stdint.h>

#define FW89_AUDIO_STREAM_SIZE     9192
#define FW89_DSP_STREAMS_SIZE      4
#define FW89_AUDIO_ROUTE_SIZE      0x2ca6
#define FW89_AUDIO_MIDI_TABLE_SIZE (0xd0e * 2)
#define FW89_AUDIO_MIDI_WAVES_SIZE (0x1575 * 2)
#define FW89_SRT_TONES_SIZE        0
#define FW89_AUDIO_MIDI_TABLE      FW89_AUDIO_MIDI_TABLE

extern const uint8_t fw89_srt_tones[];
#define FW89_SRT_TONES fw89_srt_tones
extern const uint8_t FW89_AUDIO_STREAM[FW89_AUDIO_STREAM_SIZE], FW89_DSP_STREAMS[FW89_DSP_STREAMS_SIZE],
        FW89_AUDIO_ROUTE[FW89_AUDIO_ROUTE_SIZE];
extern const uint8_t FW89_AUDIO_MIDI_TABLE[FW89_AUDIO_MIDI_TABLE_SIZE],
        FW89_AUDIO_MIDI_WAVES[FW89_AUDIO_MIDI_WAVES_SIZE];
