/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Makes machine code that was just written to memory safe to run. */
void fw89_instruction_cache_sync(const void *address, size_t size);

#ifdef __cplusplus
}
#endif
