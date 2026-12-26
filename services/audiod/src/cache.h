/* SPDX-License-Identifier: MIT */
/*
 * Compressed read-ahead (doc/audiod.md, "Buffering"): a pool of fixed-size blocks over up to two
 * open files (the current track and the preloaded next one, in either slot) and a reader thread
 * that does all file I/O. The decoder reads through a struct dec_reader per file. Blocks the
 * decoder needs now are read first; otherwise the reader fills the blocks after the decoder's
 * sequential position in the active file, so a storage stall is covered by what is already read.
 *
 * Sequential position: a read that continues where the previous read of that file ended. Seeks
 * into a container's tables (MP4) are served and cached like any read but don't move it.
 */
#ifndef FW89_AUDIOD_CACHE_H
#define FW89_AUDIOD_CACHE_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audiod/decoder.h"

#define ACACHE_FILES 2

struct acache;

struct acache_file {
	struct dec_reader r;
	struct acache *c;
	unsigned int slot;
	uint64_t pos, size, last_end;
};

struct acache_stats {
	uint32_t hits, misses; /* blocks found / waited for by the decoder */
	uint32_t reads;        /* blocks read from storage */
	uint32_t max_wait_ms;  /* the decoder's longest wait for a block */
	uint32_t retries;      /* blocks the decoder waits for that were read again after an error */
	uint32_t ahead_bytes;  /* read ahead of the active file's position, now */
	int32_t error;         /* last read error (negative errno) */
};

/* Test hook: called by the reader thread before every pread. */
typedef void (*acache_hook)(void *arg, unsigned int slot, uint64_t offset);

/* block_size and blocks: the pool; prio: the reader thread's priority (0: default). */
struct acache *acache_create(size_t block_size, unsigned int blocks, int prio);
void acache_destroy(struct acache *c);
void acache_set_hook(struct acache *c, acache_hook hook, void *arg);

/* Opens path in a slot (closing what was there); fills *f, whose reader serves the file. */
int acache_open(struct acache *c, unsigned int slot, const char *path, struct acache_file *f);
void acache_close(struct acache *c, unsigned int slot);
/* The slot whose sequential position the reader fills ahead of. */
void acache_set_active(struct acache *c, unsigned int slot);
void acache_get_stats(struct acache *c, struct acache_stats *s);
/* How long the decoder has waited for blocks, all together. */
uint32_t acache_waited_ms(struct acache *c);
/* The longest read of a block since the last call, in ms. */
uint32_t acache_slowest_ms(struct acache *c);

#endif
