/* SPDX-License-Identifier: MIT */
/*
 * javad's output buffer (java/java.h): a byte ring with one writer (the VM's thread) and one
 * reader (the UI thread). Each index is a plain size_t written by one side only, so the
 * 32-bit-aligned accesses of ARM9 keep it consistent without a lock.
 */
#include <stdbool.h>
#include <string.h>

#include "java/java.h"

static char ring[JAVA_OUTPUT_BYTES];
static volatile size_t head; /* written by the reader */
static volatile size_t tail; /* written by the writer */
static volatile int pending; /* set by the writer, cleared by the reader */

/* Whether output arrived since the reader last looked. */
bool java_output_pending(void) {
	return pending;
}

void java_output_clear_pending(void) {
	pending = 0;
}

static size_t used(void) {
	return (tail - head) % sizeof(ring);
}

void java_output_write(const char *s, size_t n) {
	pending = 1;
	if (n > sizeof(ring) - 1) {
		s += n - (sizeof(ring) - 1);
		n = sizeof(ring) - 1;
	}
	for (size_t i = 0; i < n; i++) {
		ring[tail] = s[i];
		tail = (tail + 1) % sizeof(ring);
	}
	/* Room for what was written: the oldest bytes go. */
	while (used() > sizeof(ring) - 1)
		head = (head + 1) % sizeof(ring);
}

size_t java_output_read(char *buf, size_t len) {
	size_t n = used();
	pending = 0;
	if (n > len)
		n = len;
	for (size_t i = 0; i < n; i++) {
		buf[i] = ring[head];
		head = (head + 1) % sizeof(ring);
	}
	return n;
}
