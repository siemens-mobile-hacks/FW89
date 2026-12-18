/* SPDX-License-Identifier: MIT */
#ifndef FW89_TEST_MEMCOUNT_H
#define FW89_TEST_MEMCOUNT_H

#include <stddef.h>

/* Heap in use and its peak, in bytes requested; see memcount.c. */
size_t memcount_current(void);
size_t memcount_peak(void);
void memcount_reset_peak(void);
/* The allocation after the next n ones fails (malloc, calloc or realloc returns NULL); n < 0
 * cancels. */
void memcount_fail_after(int n);

#endif
