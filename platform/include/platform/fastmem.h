/* SPDX-License-Identifier: MIT */
/* The CPU's data TCM (hal/tcm.h) for one user at a time. Internal to the firmware: not in the
 * SDK. */
#pragma once

#include <stddef.h>

/* The memory, zeroed and aligned to 32 bytes, and its size, or NULL while someone has it or if
 * the phone has none. The CPU only: never a DMA's or a driver's buffer. Any thread. */
void *fastmem_claim(size_t *size);
void fastmem_release(void *mem);
