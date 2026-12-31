/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fills exactly size bytes or returns a negative errno. On failure discard all output. Available to
 * a worker without a TLS session. */
int fw89_random_fill(void *buffer, size_t size);

#ifdef __cplusplus
}
#endif
