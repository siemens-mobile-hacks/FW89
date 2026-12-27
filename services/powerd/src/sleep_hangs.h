/* SPDX-License-Identifier: MIT */
/*
 * The runs that ended in a deep sleep, kept over the starts with the build they were in: after the second
 * one FW89 doesn't sleep any more, or a phone whose sleep hangs would switch itself off in every other
 * run. Another build starts from none.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SLEEP_HANGS_MAX 2

/* A kept value: the build's id without its top nibble, above three bits of count. */
static inline unsigned int sleep_hangs_count(int32_t kept, uint32_t build) {
	return (uint32_t)kept >> 3 == (build & 0x0FFFFFFFu) ? (uint32_t)kept & 7u : 0;
}

/* The value to keep, at a start. */
static inline int32_t sleep_hangs_next(int32_t kept, uint32_t build, bool hung) {
	const unsigned int n = sleep_hangs_count(kept, build) + (hung ? 1u : 0u);

	return n ? (int32_t)((build & 0x0FFFFFFFu) << 3 | (n < 7u ? n : 7u)) : 0;
}
