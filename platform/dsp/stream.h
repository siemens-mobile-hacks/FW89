/* SPDX-License-Identifier: MIT */
/*
 * The stock DSP startup stream in FW89's stock region (tools/fw89img/README.md, "Stock region
 * layout"; doc/hw/dsp-boot.md): finding it, checking it and walking its boot records. Plain C
 * on byte buffers, so the host tests run it too.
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

/* Stock region entry types (tools/fw89img/README.md, "Stock region layout"). */
#define DSP_STOCK_STREAM    1u
#define DSP_STOCK_MIDI_BANK 2u
#define DSP_STOCK_NTC_TABLE 3u /* doc/hw/battery.md fact 33 */
#define DSP_STOCK_AUDIO_SCRIPT 4u /* doc/hw/audio-scripts.md, D85 */

struct dsp_stock_entry {
	const uint8_t *data;
	size_t size;
	uint16_t extra; /* the type-specific word */
	uint32_t from;  /* the stock firmware address it was copied from */
};

/* The first entry of type in the stock region: 0, -ENOENT or -EBADMSG as dsp_stream_find(). */
int dsp_stock_entry(const uint8_t *region, size_t size, uint16_t type, struct dsp_stock_entry *e);
/* The nth (from 0) entry of TYPE: an install file for several phones holds one audio script per
 * phone. */
int dsp_stock_entry_nth(
        const uint8_t *region, size_t size, uint16_t type, unsigned nth, struct dsp_stock_entry *e);

/*
 * Finds the DSP stream entry in the stock region at region (size bytes). Returns 0, -ENOENT
 * when the region has no index or no DSP stream, -EBADMSG when the index is inconsistent.
 */
int dsp_stream_find(const uint8_t *region, size_t size, struct dsp_stream *s);

/*
 * The stream as the stock firmware stores it at data: records up to and including the BRANCH,
 * within size bytes (what tools/fw89img copies into the stock region). For mask. -EBADMSG when a
 * record isn't PLOAD, DLOAD or BRANCH or the BRANCH isn't within size; dsp_stream_check() follows.
 */
int dsp_stream_at(const uint8_t *data, size_t size, uint16_t mask, struct dsp_stream *s);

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

/*
 * RAM boot: an accepted stream anywhere in the stock firmware at area (size bytes), for any
 * firmware version (doc/hw/dsp-boot.md fact 23). Tries the offset hint first (SIZE_MAX for none),
 * then every 2-byte aligned chain of records that starts with a PLOAD to P:0000, as the stock
 * stores its streams (fact 18). Returns 0 with s checked and its hash one of the count accepted,
 * or -ENOENT.
 */
int dsp_stream_search(const uint8_t *area, size_t size, size_t hint, uint16_t mask,
        size_t max_words, const uint8_t (*accepted)[SHA256_BYTES], size_t count,
        struct dsp_stream *s);

static inline uint16_t dsp_le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}
