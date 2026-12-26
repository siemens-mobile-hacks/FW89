/* SPDX-License-Identifier: MIT */
/* What a flash block needs to hold what is wanted, and the counts on the screen
 * (test/host/lib/test_upd89.c). */
#pragma once

#include <stdint.h>
#include <string.h>

enum block_need { BLOCK_SAME, BLOCK_PROGRAM, BLOCK_ERASE };

/*
 * As recovery89: nothing for a block that holds the data already, an erase only if a piece that
 * changes isn't blank. A piece is the chip's write buffer: on the EL71's flash a programmed region
 * takes no second program (doc/hw/nor-flash.md fact 16).
 */
static inline enum block_need block_need(
        const uint8_t *now, const uint8_t *want, uint32_t size, uint32_t piece) {
	enum block_need need = BLOCK_SAME;

	for (uint32_t at = 0; at < size; at += piece) {
		uint32_t n = size - at < piece ? size - at : piece;
		if (!memcmp(now + at, want + at, n))
			continue;
		for (uint32_t i = 0; i < n; i++)
			if (now[at + i] != 0xFF)
				return BLOCK_ERASE;
		need = BLOCK_PROGRAM;
	}
	return need;
}

/* Tenths of a MB. */
struct tally {
	uint32_t checked, written, same;
};

/*
 * Of the update's bytes, CHECKED are done with and WRITTEN of them were written. Rounded one by
 * one, the numbers wouldn't add up, and with one of them as the others' difference 0.125 MB would
 * go back and forth between 0.1 and 0.2. So the parts make up the first and none ever goes down.
 */
static inline void tally_count(struct tally *t, uint32_t checked, uint32_t written) {
	uint32_t all = (uint32_t)((checked * 10ull + (1u << 19)) >> 20);
	uint32_t same = (uint32_t)(((checked - written) * 10ull + (1u << 19)) >> 20);

	if (same < t->same)
		same = t->same;
	if (same > all - t->written)
		same = all - t->written;
	t->checked = all;
	t->same = same;
	t->written = all - same;
}
