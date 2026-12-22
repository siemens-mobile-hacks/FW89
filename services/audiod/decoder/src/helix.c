/* SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdlib.h>
#include <utils/helix_memory.h>
#include "audiod/helix.h"

#ifdef FW89_SGOLD_FULL
/*
 * One MP3 decoder's state in the internal SRAM: a cache line from it takes a ninth of the 700 ns
 * of the SGOLDs' SDRAM, and the state is three times the D-cache. Helix allocates a decoder at
 * once and frees it at once, on audiod's decode thread or with it waiting (player.c, dec_busy), so
 * the pool is only refilled once empty; whatever doesn't fit comes from the heap.
 */
#define FAST_SIZE (26u * 1024u)
static uint8_t fast[FAST_SIZE] __attribute__((section(".sram_noinit"), aligned(32)));
static size_t fast_used;
static unsigned int fast_live;

bool helix_is_fast(const void *ptr) {
	return (uintptr_t)ptr - (uintptr_t)fast < FAST_SIZE;
}

bool helix_fast_free(void) {
	return __atomic_load_n(&fast_live, __ATOMIC_ACQUIRE) == 0;
}

static void *fast_alloc(size_t size) {
	size = (size + 31u) & ~(size_t)31u;
	if (helix_fast_free())
		fast_used = 0;
	if (size > FAST_SIZE - fast_used)
		return NULL;
	void *p = fast + fast_used;
	fast_used += size;
	__atomic_add_fetch(&fast_live, 1, __ATOMIC_ACQ_REL);
	return p;
}
#else
bool helix_is_fast(const void *ptr) {
	(void)ptr;
	return true;
}

bool helix_fast_free(void) {
	return false;
}
#endif

void *helix_malloc(int size) {
	if (size <= 0)
		return NULL;
#ifdef FW89_SGOLD_FULL
	void *p = fast_alloc((size_t)size);
	if (p)
		return p;
#endif
	return malloc((size_t)size);
}

void helix_free(void *ptr) {
#ifdef FW89_SGOLD_FULL
	if (helix_is_fast(ptr)) {
		__atomic_sub_fetch(&fast_live, 1, __ATOMIC_ACQ_REL);
		return;
	}
#endif
	free(ptr);
}

static struct helix_stats counters;

struct helix_stats helix_stats_read(void) {
	return counters;
}

void helix_frame(bool ok) {
	if (ok)
		counters.frames++;
	else
		counters.errors++;
}
