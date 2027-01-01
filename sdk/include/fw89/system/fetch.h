/* SPDX-License-Identifier: MIT */
/*
 * One HTTP/1.1 transfer on a thread (fetch.c): the app starts it, polls its progress and joins it
 * when done. It resolves, connects, secures (https: the SDK's TLS client, fw89/tls.h), sends
 * the request and reads up to FETCH_MAX bytes into memory or streams to a sink. Status, headers
 * of interest and errors come back in the result. A broken download can resume twice, after a wait,
 * with an exact Range request, without replaying bytes to the sink.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/tls.h>

#include <fw89/system/url.h>

#define FETCH_MAX         (64u * 1024u) /* body bytes kept; the rest of a longer page is dropped */
#define FETCH_HEADERS_MAX 4096          /* bytes of status line and headers read */
#ifndef FETCH_TIMEOUT_MS
#define FETCH_TIMEOUT_MS (5 * 60 * 1000) /* without a byte for this long: failed */
#endif
#define FETCH_STACK_SIZE (32 * 1024) /* getaddrinfo, the socket calls and the TLS handshake */

enum fetch_state {
	FETCH_RESOLVING,
	FETCH_CONNECTING,
	FETCH_SECURING,
	FETCH_SENDING,
	FETCH_RECEIVING,
	FETCH_PACKING,
};

struct fetch_progress {
	uint8_t state;  /* enum fetch_state */
	uint32_t bytes; /* body bytes so far */
	uint32_t total; /* Content-Length, 0 for none or chunked */
	bool finished;
};

struct fetch_result {
	int status;      /* the HTTP status code, 0 when the answer wasn't HTTP */
	char reason[32]; /* the status line's text */
	char location[URL_MAX + 1];
	bool location_long; /* there was one, too long for location, which is empty then */
	char content_type[48];
	uint32_t content_length; /* the header's value, 0 for none */
	bool has_length;         /* the header was there: 0 is a length too */
	bool chunked;
	bool gzip, unsupported_encoding; /* content coding, independent of chunk framing */
	bool truncated;                  /* more than FETCH_MAX bytes came: the body is cut */
	bool incomplete;   /* the connection ended before the length or the last chunk that it said */
	bool no_body;      /* 1xx, 204, 304 or a HEAD-like answer: nothing to read */
	int err;           /* 0, -ECANCELED, or the errno of the failure */
	uint8_t tls_error; /* enum fw89_tls_error: why TLS refused (0: no TLS reason, the socket's) */
	char tls_text[96]; /* the same in English, for the log (fw89_tls_get_error_text) */
	char *body;        /* malloc'd, NUL-terminated at len; NULL without one or without memory */
	size_t len;
};

typedef struct fetch fetch;

/* Starts the GET of u on a thread. prio > 0 sets the thread's priority (SCHED_FIFO). NULL with
 *err set on failure. */
fetch *fetch_start(const struct url *u, int prio, int *err);
/* Transform a complete 200 response on the worker. The result body must remain freeable. */
fetch *fetch_transform(
        const struct url *u, int prio, int *err, int (*transform)(struct fetch_result *));
void fetch_watch(fetch *f, void (*post)(int), int signal);
void fetch_get(fetch *f, struct fetch_progress *out);
/* Asks the thread to stop at its next socket call. */
void fetch_cancel(fetch *f);
/* Cancels f and lets it go without waiting: its answer is dropped, and the thread frees f when
   it ends (a name being resolved can't be stopped). f is gone after the call. */
void fetch_drop(fetch *f);
/* Waits for the thread to end and frees f. Returns res->err (0 on success, -ECANCELED, or the
   errno negated); res gets the answer (res->body is the caller's to free). */
int fetch_finish(fetch *f, struct fetch_result *res);

/* Stream a fixed-length HTTP 200 body instead of buffering a page. The worker calls write;
   fetch_drop runs discard before it returns. Otherwise the caller owns ctx after finish. */
struct fetch_sink {
	void *ctx;
	int (*write)(void *ctx, const char *data, size_t len);
	void (*discard)(void *ctx);
	uint32_t size;
};
fetch *fetch_stream(const struct url *u, int prio, int *err, const struct fetch_sink *sink);
/* Pack the system log directory on the worker, then POST the ZIP over HTTPS. */
fetch *fetch_upload_logs(const struct url *u, int prio, int *err, const char *description);
/* Worker only. On success the caller frees the compressed snapshot. */
int fw89_log_zip(void **data, size_t *size, bool (*cancel)(void *), void *ctx);

/* Decode one bounded HTTP response after transfer framing has been removed. */
int fetch_gunzip(char **data, size_t *len);
