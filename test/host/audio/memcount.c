/* SPDX-License-Identifier: MIT */
/*
 * Counting allocator for the decoder tools: linked with -Wl,--wrap=malloc,--wrap=calloc,
 * --wrap=realloc,--wrap=free, it sees every allocation of the decoders, including the
 * vendored ones, and keeps the current and peak heap use (payload bytes). It can also fail one
 * allocation on request.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "memcount.h"

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);

#define HDR sizeof(max_align_t)

static size_t cur, peak;
static long fail_in = -1;

static bool fail_now(void) {
	if (fail_in < 0)
		return false;
	return fail_in-- == 0;
}

static void account(size_t add, size_t sub) {
	cur = cur + add - sub;
	if (cur > peak)
		peak = cur;
}

void *__wrap_malloc(size_t n) {
	unsigned char *p;

	if (n > SIZE_MAX - HDR || fail_now())
		return NULL;
	p = __real_malloc(n + HDR);
	if (!p)
		return NULL;
	memcpy(p, &n, sizeof(n));
	account(n, 0);
	return p + HDR;
}

void *__wrap_calloc(size_t n, size_t size) {
	void *p;

	if (size && n > SIZE_MAX / size)
		return NULL;
	p = __wrap_malloc(n * size);
	if (p)
		memset(p, 0, n * size);
	return p;
}

void __wrap_free(void *p) {
	size_t n;

	if (!p)
		return;
	p = (unsigned char *)p - HDR;
	memcpy(&n, p, sizeof(n));
	account(0, n);
	__real_free(p);
}

void *__wrap_realloc(void *p, size_t n) {
	size_t old;
	unsigned char *q;

	if (!p)
		return __wrap_malloc(n);
	if (n > SIZE_MAX - HDR || fail_now())
		return NULL;
	q = (unsigned char *)p - HDR;
	memcpy(&old, q, sizeof(old));
	q = __real_realloc(q, n + HDR);
	if (!q)
		return NULL;
	memcpy(q, &n, sizeof(n));
	account(n, old);
	return q + HDR;
}

size_t memcount_current(void) {
	return cur;
}

size_t memcount_peak(void) {
	return peak;
}

void memcount_reset_peak(void) {
	peak = cur;
}

void memcount_fail_after(int n) {
	fail_in = n;
}
