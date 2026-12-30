/* SPDX-License-Identifier: MIT */
#pragma once

#include <stddef.h>

#include <java/java.h>

/*
 * phoneME ObjectHeap::adjust_heap_size reserves the whole capacity plus an
 * 8 KiB marking stack. PCSL's pcsl_chunkheap also needs alignment (128 bytes)
 * and a descriptor. Allow 16 KiB in total for those and startup allocations.
 * The second chunk holds the mark bitmap (capacity / 32) and slice table.
 * Both chunks and the VM thread stack come out of D68's native reserve.
 */
#define JAVA_HEAP_EXTRA (16u * 1024u)

struct java_heap_room {
	size_t free_bytes;
	size_t largest;
};

#ifdef __NuttX__
#include <malloc.h>
#include <stdlib.h>

/* The free memory and the largest hole while a block of BYTES is held. */
static inline struct java_heap_room heap_probe(size_t bytes) {
	void *block = malloc(bytes);
	if (!block)
		return (struct java_heap_room){0};
	struct mallinfo mi = mallinfo();
	free(block);
	return (struct java_heap_room){.free_bytes = mi.fordblks, .largest = mi.mxordblk};
}

#endif

/* Probe with the main chunk held, so the bitmap must fit in a remaining hole.
   The console estimates before the VM thread exists. Startup already paid for
   the stack and checks the actual layout after that allocation. */
static inline size_t java_heap_capacity(size_t stack_paid,
        struct java_heap_room (*probe)(size_t bytes)) {
	for (size_t heap = JAVA_MIDP_HEAP_BYTES; heap >= JAVA_MIDP_HEAP_MIN_BYTES;
	     heap = heap > JAVA_MIDP_HEAP_MIN_BYTES &&
	                     heap - JAVA_MIDP_HEAP_MIN_BYTES < 1024u * 1024u
	             ? JAVA_MIDP_HEAP_MIN_BYTES
	             : heap - 1024u * 1024u) {
		struct java_heap_room room = probe(heap + JAVA_HEAP_EXTRA);
		if (room.free_bytes >= JAVA_HEAP_RESERVE_BYTES - stack_paid - JAVA_HEAP_EXTRA &&
		        room.largest >= heap / 16u)
			return heap;
	}
	return 0;
}
