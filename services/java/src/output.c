/* SPDX-License-Identifier: MIT */
/*
 * javad's output buffer (java/java.h): a byte ring with one writer (the VM's thread) and one
 * reader (the UI thread). Each counter is a plain size_t written by one side only, so the
 * 32-bit-aligned accesses of ARM9 keep it consistent without a lock. They count bytes and never
 * go back: the writer overwrites the oldest bytes, and the reader sees by how much it was
 * overtaken and skips them.
 */
#include <assert.h>
#include <stdbool.h>
#include <string.h>

#include "java/java.h"

/* One byte less is kept: the writer may be in the middle of replacing the oldest one. */
#define KEPT (sizeof(ring) - 1)

static char ring[JAVA_OUTPUT_BYTES];
static_assert((sizeof(ring) & (sizeof(ring) - 1)) == 0, "the counters wrap at 2^32");
static volatile size_t head; /* bytes read or skipped: written by the reader */
static volatile size_t tail; /* bytes ever written: written by the writer */
static volatile int pending; /* set by the writer, cleared by the reader */

/* Whether output arrived since the reader last looked. */
bool java_output_pending(void) {
	return pending;
}

void java_output_clear_pending(void) {
	pending = 0;
}

void java_output_write(const char *s, size_t n) {
	size_t t = tail;

	for (size_t i = 0; i < n; i++) {
		ring[t % sizeof(ring)] = s[i];
		tail = ++t;
	}
	/* Last: a reader that comes in between clears it, and the rest would go unannounced. */
	pending = 1;
}

size_t java_output_read(char *buf, size_t len) {
	size_t from, n;

	pending = 0;
	do {
		from = head;
		n = tail - from;
		if (n > KEPT) {
			from = tail - KEPT;
			n = KEPT;
		}
		if (n > len)
			n = len;
		for (size_t i = 0; i < n; i++)
			buf[i] = ring[(from + i) % sizeof(ring)];
		/* Again when the writer overtook the copy. */
	} while (tail - from > KEPT);
	head = from + n;
	return n;
}
