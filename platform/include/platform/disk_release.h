/* SPDX-License-Identifier: MIT */
/*
 * The mark on an erase block of a partition that isn't /data's (D155). When the border between the
 * apps area and /data moves without an erase of /data, one mark in a partition says at once that
 * the whole partition is the apps area's, whatever labels its other blocks still have.
 *
 * sieffs's block header on every phone: the label in 8 bytes, the erase count, and the state in the
 * last 4 of 16 bytes. A mark is the state 0, which no volume's mount takes for a block with files,
 * and MARK in the block's third 16 bytes.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define DISK_RELEASE_OFFSET 32u
#define DISK_RELEASE_MARK "FW89: not /data" /* 16 bytes with its 0 */

/* BLOCK: the erase block where it is mapped, its header at offset HEADER. */
static inline bool disk_released(const uint8_t *block, uint32_t header) {
	static const uint8_t zero[4];
	return !memcmp(block + DISK_RELEASE_OFFSET, DISK_RELEASE_MARK, 16) &&
	       !memcmp(block + header + 12, zero, 4);
}
