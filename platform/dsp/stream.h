/* SPDX-License-Identifier: MIT */
/*
 * The stock DSP startup stream (doc/hw/dsp-boot.md) and the index of the stock data the image
 * carries (tools/fw89img/README.md, "Stock data index"): checking the stream the image carries
 * (tools/dsp_bundle.py, D12) and walking its boot records. Plain C on byte buffers, so the host
 * tests run it too.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sha256.h"

struct dsp_stream {
	const uint8_t *data;
	size_t size;
	uint16_t mask;    /* the mask ROM revision the index names */
	uint32_t from;    /* stock firmware address it was copied from */
	uint16_t branch;  /* entry point of the closing BRANCH */
	uint16_t records; /* PLOAD and DLOAD records */
	uint32_t words;   /* their payload words */
	uint8_t sha256[SHA256_BYTES];
};

struct dsp_record {
	uint16_t type; /* enum hal_dsp_boot: PLOAD or DLOAD */
	uint16_t address;
	uint16_t count;
	const uint8_t *data; /* count little-endian words */
};

/* Stock data index entry types (tools/fw89img/README.md, "Stock data index"). */
#define DSP_STOCK_STREAM    1u
#define DSP_STOCK_MIDI_BANK 2u
#define DSP_STOCK_NTC_TABLE 3u /* doc/hw/battery.md fact 33 */
#define DSP_STOCK_AUDIO_SCRIPT 4u /* doc/hw/audio-scripts.md, D85 */
#define DSP_STOCK_SRT_TONES    5u /* doc/hw/srt.md fact S2: the stock's table of SRT tones */
#define DSP_STOCK_DRUM_PANS    6u /* doc/hw/dsp-midi.md fact 11 */

struct dsp_stock_entry {
	const uint8_t *data;
	size_t size;
	uint16_t extra; /* the type-specific word */
	uint32_t from;  /* the stock firmware address it was copied from */
	const uint8_t *sha256; /* the index's SHA-256 of the data (32 bytes), written at build time */
};

/* The nth (from 0) entry of TYPE in the image's own copy of the phone's stock data, bundled at
 * build time from FW89_FULLFLASH_<PHONE> (tools/embedded_audio.py): 0, -ENOENT (none, or no
 * bundle in this build) or -EBADMSG. Nothing is read from the phone's flash. */
int dsp_bundled_entry(uint16_t type, unsigned nth, struct dsp_stock_entry *e);

/* The first entry of type in a stock index: 0, -ENOENT or -EBADMSG as dsp_stream_find(). */
int dsp_stock_entry(const uint8_t *region, size_t size, uint16_t type, struct dsp_stock_entry *e);
/* The nth (from 0) entry of TYPE: an install file for several phones holds one audio script per
 * phone. */
int dsp_stock_entry_nth(
        const uint8_t *region, size_t size, uint16_t type, unsigned nth, struct dsp_stock_entry *e);

/*
 * Finds the DSP stream entry in a stock data index at region (size bytes). Returns 0, -ENOENT
 * when there is no index or no DSP stream, -EBADMSG when the index is inconsistent.
 */
int dsp_stream_find(const uint8_t *region, size_t size, struct dsp_stream *s);

/*
 * The stream as the stock firmware stores it at data: records up to and including the BRANCH,
 * within size bytes (what tools/dsp_bundle.py copies into the image). For mask. -EBADMSG when a
 * record isn't PLOAD, DLOAD or BRANCH or the BRANCH isn't within size; dsp_stream_check() follows.
 */
int dsp_stream_at(const uint8_t *data, size_t size, uint16_t mask, struct dsp_stream *s);

/*
 * The first of the streams that lie one behind the other in size bytes at data whose hash is accepted,
 * checked as by dsp_stream_check(): 0, -ENOENT when none is, -EBADMSG at a malformed one.
 */
int dsp_stream_pick(const uint8_t *data, size_t size, uint16_t mask, size_t max_words,
        const uint8_t (*accepted)[SHA256_BYTES], size_t count, struct dsp_stream *s);

/*
 * Walks the records (PLOAD/DLOAD of at most max_words words each, closed by exactly one
 * BRANCH at the end), fills in branch, records, words and sha256. -EBADMSG if malformed.
 */
int dsp_stream_check(struct dsp_stream *s, size_t max_words);

/* Calls fn for each PLOAD/DLOAD record of a checked stream; stops at fn's first error. */
int dsp_stream_walk(
        const struct dsp_stream *s, int (*fn)(const struct dsp_record *, void *), void *arg);

/* The hash is one of the count accepted ones. */
bool dsp_stream_accepted(
        const struct dsp_stream *s, const uint8_t (*accepted)[SHA256_BYTES], size_t count);

static inline uint16_t dsp_le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}
