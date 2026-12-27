/* SPDX-License-Identifier: MIT */
/*
 * A recording's file: a WAV at the microphone's 16 kHz, PCM as it was recorded, 32 KB a second, or
 * IMA ADPCM, about 8 KB; or the DSP's AMR frames in an .amr file, 1.6 KB, on a phone that has them.
 * No header has a length that must be right, so a file cut by a lost battery or a pulled card plays
 * up to its last sync. SDK and POSIX only (test/host/apps/test_recorder_wav.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/audio.h>

#define WAV_RATE FW89_CAPTURE_RATE_WIDE

enum wav_format {
	WAV_PCM,
	WAV_IMA,
	WAV_AMR
};

struct wav {
	int fd;
	enum wav_format format;
	int err;         /* the first one; nothing is written after it */
	int state;       /* of the ADPCM encoder */
	uint64_t bytes;  /* of sound in the file */
	uint64_t limit;  /* most bytes of sound; -ENOSPC after it */
	uint64_t synced; /* bytes at the last sync that worked: the file keeps them */
	uint64_t next_us; /* when the next block of sound is due; 0 at a start or after a pause */
	unsigned have, used;
	int16_t pcm[FW89_IMA_SAMPLES]; /* an ADPCM block's */
	uint8_t out[32 * FW89_IMA_BLOCK];
};

/* The header's length, and the bytes of sound a second. */
unsigned wav_header(enum wav_format format);
unsigned wav_bytes_s(enum wav_format format);
/* Writes the header to fd, an empty file. 0 or a negative errno, as all of these. */
int wav_begin(struct wav *w, int fd, enum wav_format format, uint64_t limit);
/* n samples that the microphone heard at t_us; lost ones before them become silence. */
int wav_put(struct wav *w, const int16_t *pcm, unsigned n, uint64_t t_us);
/* The same for an AMR frame (FW89_CAPTURE_AMR); all of a file have the same size. */
int wav_put_amr(struct wav *w, const int16_t frame[FW89_CAPTURE_AMR_WORDS], uint64_t t_us);
/* The next samples follow the last ones, whatever their time. */
void wav_pause(struct wav *w);
/* Writes out whole blocks and syncs, so that the file keeps them. */
int wav_sync(struct wav *w);
/* Writes the rest, with the real sizes in the header if in_place (not on /data, where a file is
   never rewritten), and closes fd. */
int wav_end(struct wav *w, bool in_place);
uint32_t wav_ms(const struct wav *w);
/* Bytes of sound to milliseconds, and back. */
uint64_t wav_bytes_ms(enum wav_format format, uint64_t bytes);
uint64_t wav_ms_bytes(enum wav_format format, uint64_t ms);

/* The length of any WAV file with one byte rate, or .amr file with one frame size. -EINVAL for
   something else. */
int wav_length(const char *path, uint32_t *ms);
