/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>

/* Advanced runtime support (SDK 0.103). After writing native instructions,
 * synchronize the modified range before executing it or sharing the entry
 * point. This may do nothing on systems with coherent instruction caches.
 * The caller provides executable storage and synchronizes access across
 * threads. A zero-length range is ignored. */
void fw89_code_sync(const void *address, size_t bytes);
