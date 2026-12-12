/* SPDX-License-Identifier: MIT */
/* The Jazelle DBX probe for the debug console (doc/java.md "Jazelle"); not in the SDK. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Reports the Jazelle registers through print, one line a call. With code (len bytes, at most
   HAL_JAZELLE_CODE_MAX; len 0: iload_0, iconst_3, iadd, impdep1), it also runs it through BXJ
   with interrupts masked, locals 0x10, 0x20, 0x30, 0x40, and reports how it came back. Returns
   0, or -1 when the run could not be set up. */
int jazelle_probe(const uint8_t *code, size_t len, void (*print)(const char *line));
