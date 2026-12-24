/* SPDX-License-Identifier: MIT */
/* When a running program's output is announced (vm.c): the first at once, then at most every
   JAVA_OUTPUT_MS however much it prints. */
#pragma once

#include <stdbool.h>

#include <java/java.h>

struct java_output_rate {
	bool fresh; /* written since the last announcement */
	long long next; /* no announcement before this time */
};

/* The ms until the output is to be announced, -1 when there is none. 0: now, which counts as
   done. */
static inline long java_output_due(struct java_output_rate *r, long long now_ms) {
	if (!r->fresh)
		return -1;
	if (now_ms < r->next)
		return (long)(r->next - now_ms);
	r->fresh = false;
	r->next = now_ms + JAVA_OUTPUT_MS;
	return 0;
}
