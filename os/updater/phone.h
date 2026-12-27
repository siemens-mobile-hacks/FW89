/* SPDX-License-Identifier: MIT */
/* What differs between the phones the updater runs on: sgold2.c (PMB8876), sgold.c (PMB8875). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <hal/cfi.h>
#include <platform/updater.h>

/* Once, after the console and before the first check: false for a request it can't serve. */
bool phone_begin(const struct updater_request *req);
/* The end of what an update may write. */
uint32_t phone_end(void);
/* Whether all of [addr, addr + size) may be written. */
bool phone_writable(uint32_t addr, uint32_t size);
/* Whether the chip is one FW89 writes on this phone. */
bool phone_chip(const struct hal_cfi_chip *c);
/* After hal_cfi_unlock(), and after hal_cfi_lock() with what the first returned in *DONE. */
int phone_unprotect(const struct hal_cfi_chip *c, uint32_t block, int err, bool *done);
void phone_protect(const struct hal_cfi_chip *c, uint32_t block, bool done);
/* The last write is made, or refused: the phone restarts. */
_Noreturn void phone_leave(void);

/* How long the last picture stays. */
#ifdef FW89_SGOLD_ONLY
#define DONE_MS 8000u /* it says what to do if the phone stays off */
#else
#define DONE_MS 4000u
#endif
