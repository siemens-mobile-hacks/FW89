/* SPDX-License-Identifier: MIT */
/* Cache maintenance for code written at run time (the Java VM's dynamic compiler, doc/java.md
   "Speed"). Internal to the firmware: not in the SDK. */
#pragma once
#include <stddef.h>

/* Makes the len bytes at addr, just written as data, executable: cleans the D-cache and
   invalidates the I-cache over them. Any thread. */
void cache_code_sync(const void *addr, size_t len);
