/* SPDX-License-Identifier: MIT */
/* SHA-256 (FIPS 180-4), for checking the stock DSP stream against the board's accepted hashes. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define SHA256_BYTES 32

void fw89_sha256(const void *data, size_t n, uint8_t digest[SHA256_BYTES]);
