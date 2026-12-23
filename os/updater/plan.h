/* SPDX-License-Identifier: MIT */
/* What a flash block needs to hold what is wanted (test/host/platform/test_updater_plan.c). */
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
