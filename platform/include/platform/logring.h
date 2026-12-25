/* SPDX-License-Identifier: MIT */
/*
 * The system log's RAM ring (doc/decisions.md D101): bytes as the console got them, each line
 * opened by a stamp (LOGRING_MARK, the uptime in ms and the wall clock in s, little endian).
 * No locking here: the caller serialises (os/nuttx: interrupts off). Pure C, host-tested.
 */
#ifndef FW89_PLATFORM_LOGRING_H
#define FW89_PLATFORM_LOGRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOGRING_MARK  0x1E
#define LOGRING_STAMP 9u
/* The longest stamp logfmt_run writes: "2026-12-15 10:00:00 up=4294967.295 ". */
#define LOGFMT_STAMP_MAX 40u

struct logring {
	uint8_t *buf;
	uint32_t size; /* a power of two */
	uint32_t head; /* bytes ever written; wraps */
	bool mid_line;
	bool full;
};

void logring_init(struct logring *r, uint8_t *buf, uint32_t size);

/* Starting cursor of the last count bytes, clipped to data actually written. */
static inline uint32_t logring_tail(const struct logring *r, uint32_t count) {
	uint32_t available = r->full ? r->size : r->head;
	return r->head - (count < available ? count : available);
}

/* Appends text: CR dropped, control characters but LF and TAB (and the mark) made '.', a stamp
   before the first byte of each line. */
void logring_put(struct logring *r, const char *s, size_t n, uint32_t up_ms, uint32_t rt_s);

/* Copies from *pos (a head value) up to cap bytes and advances *pos. When *pos is older than the
   ring holds, *lost gets the bytes overwritten and the copy starts at the oldest kept byte. */
size_t logring_read(
        const struct logring *r, uint32_t *pos, uint8_t *out, size_t cap, uint32_t *lost);

/* Raw ring bytes to text lines, across calls. */
struct logfmt {
	uint8_t have; /* stamp bytes collected after a mark, 0 when in text */
	bool in_stamp;
	bool skip; /* after a loss or at a tail's start: until the next mark */
	uint8_t stamp[8];
};

/* Starts at the next mark (a ring tail or after a loss may begin mid-line). */
void logfmt_resync(struct logfmt *f);

/* Consumes input until it's done or out has less than LOGFMT_STAMP_MAX + 1 bytes left; returns the
   bytes written to out, *used the input consumed. */
size_t logfmt_run(
        struct logfmt *f, const uint8_t *in, size_t n, char *out, size_t cap, size_t *used);

/* "YYYY-MM-DD HH:MM:SS up=S.mmm " for a stamp; returns its length (< LOGFMT_STAMP_MAX). */
size_t logfmt_stamp(uint32_t up_ms, uint32_t rt_s, char *out);

/* What the end of a log file says of the run that wrote it. */
enum logtail {
	LOGTAIL_NONE, /* no stamped line */
	LOGTAIL_OFF,  /* a switch-off or a restart */
	LOGTAIL_CUT,  /* neither: a crash, the watchdog or the power went */
};

/* The last bytes of the file, which may begin inside a line; *up_ms gets the last line's uptime. */
enum logtail logtail_read(const char *s, size_t n, uint32_t *up_ms);

uint32_t logring_crc32(uint32_t crc, const void *data, size_t n);

#endif
