/* SPDX-License-Identifier: MIT */
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

/* Each block carries its size in front, so frees can be counted. */
#define HDR sizeof(max_align_t)

static atomic_size_t mem_current, mem_peak;

static void account(size_t add, size_t sub) {
	size_t cur = atomic_fetch_add(&mem_current, add) + add;
	atomic_fetch_sub(&mem_current, sub);
	cur -= sub;
	size_t peak = atomic_load(&mem_peak);
	while (cur > peak && !atomic_compare_exchange_weak(&mem_peak, &peak, cur))
		;
}

void *md_alloc(size_t n) {
	unsigned char *p;

	if (n > SIZE_MAX - HDR)
		return NULL;
	p = malloc(n + HDR);
	if (!p)
		return NULL;
	memcpy(p, &n, sizeof(n));
	account(n, 0);
	return p + HDR;
}

void *md_calloc(size_t n, size_t size) {
	void *p;

	if (size && n > SIZE_MAX / size)
		return NULL;
	p = md_alloc(n * size);
	if (p)
		memset(p, 0, n * size);
	return p;
}

void md_free(void *p) {
	size_t n;

	if (!p)
		return;
	p = (unsigned char *)p - HDR;
	memcpy(&n, p, sizeof(n));
	account(0, n);
	free(p);
}

void *md_realloc(void *p, size_t n) {
	size_t old;
	unsigned char *q;

	if (!p)
		return md_alloc(n);
	if (n > SIZE_MAX - HDR)
		return NULL;
	memcpy(&old, (unsigned char *)p - HDR, sizeof(old));
	/* Counted as a new block until the old one is gone, as realloc may need both. */
	account(n, 0);
	q = realloc((unsigned char *)p - HDR, n + HDR);
	if (!q) {
		account(0, n);
		return NULL;
	}
	account(0, old);
	memcpy(q, &n, sizeof(n));
	return q + HDR;
}

void mediad_mem_stats(size_t *current, size_t *peak) {
	*current = atomic_load(&mem_current);
	*peak = atomic_load(&mem_peak);
}

void mediad_mem_reset_peak(void) {
	atomic_store(&mem_peak, atomic_load(&mem_current));
}

uint32_t md_fnv(uint32_t h, const void *data, size_t n) {
	const unsigned char *p = data;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 16777619u;
	}
	return h;
}
