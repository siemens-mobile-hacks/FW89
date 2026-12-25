/* SPDX-License-Identifier: MIT */
/*
 * A recording's file: a WAV of IMA ADPCM at 8 kHz, about 4 KB a second. Its header says from the
 * start that the sound goes on to the end of the file, so a file cut by a lost battery or a
 * pulled card plays up to its last sync. SDK and POSIX only (test/host/apps/test_recorder_wav.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <fw89/audio.h>

#define WAV_HEADER 60

struct wav {
	int fd;
	int err;         /* the first one; nothing is written after it */
	int state;       /* of the encoder */
	uint64_t bytes;  /* of sound in the file */
	uint64_t limit;  /* most bytes of sound; -ENOSPC after it */
	uint64_t synced; /* bytes at the last sync that worked: the file keeps them */
	uint64_t next_us; /* when the next block of sound is due; 0 at a start or after a pause */
	unsigned have, used;
	int16_t pcm[FW89_IMA_SAMPLES];
	uint8_t out[8 * FW89_IMA_BLOCK];
};

/* Writes the header to fd, an empty file. 0 or a negative errno, as all of these. */
int wav_begin(struct wav *w, int fd, uint64_t limit);
/* n samples that the microphone heard at t_us; lost ones before them become silence. */
int wav_put(struct wav *w, const int16_t *pcm, unsigned n, uint64_t t_us);
/* The next samples follow the last ones, whatever their time. */
void wav_pause(struct wav *w);
/* Writes out whole blocks and syncs, so that the file keeps them. */
int wav_sync(struct wav *w);
/* Writes the rest, with the real sizes in the header if in_place (not on /data, where a file is
   never rewritten), and closes fd. */
int wav_end(struct wav *w, bool in_place);
uint32_t wav_ms(const struct wav *w);
/* Bytes of sound to milliseconds. */
uint64_t wav_bytes_ms(uint64_t bytes);

/* The length of any WAV file with one byte rate. -EINVAL for something else. */
int wav_length(const char *path, uint32_t *ms);
