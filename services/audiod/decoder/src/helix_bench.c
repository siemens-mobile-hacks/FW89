/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <utils/helix_memory.h>
#include "audiod/helix_bench.h"

void *helix_malloc(int size) {
	return size > 0 ? malloc((size_t)size) : NULL;
}

void helix_free(void *ptr) {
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
