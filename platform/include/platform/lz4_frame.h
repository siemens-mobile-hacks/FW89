// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stddef.h>

// LZ4 frames as used by ADB: 64 KiB maximum block, no optional fields.
// read returns the number of bytes, zero at EOF, negative on error.
struct lz4_io {
	void *ctx;
	int (*read)(void *ctx, void *data, size_t size);
	bool (*write)(void *ctx, const void *data, size_t size);
};
bool lz4_frame_encode(struct lz4_io io);
bool lz4_frame_decode(struct lz4_io io);
