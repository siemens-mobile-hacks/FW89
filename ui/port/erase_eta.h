/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Blocks timed before Erase drives shows a time left. */
#define ERASE_ETA_MIN_BLOCKS 3u

/* The time left of Erase drives' erase, from the average block time the UI has seen. */
struct erase_eta {
	bool started;
	unsigned first;
	uint32_t since_ms;
};

/* Seconds left for total - done blocks, rounded up; -1 until ERASE_ETA_MIN_BLOCKS blocks have
 * been timed since the first call. */
int32_t erase_eta_left_s(struct erase_eta *e, unsigned done, unsigned total, uint32_t now_ms);
