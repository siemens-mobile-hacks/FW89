/* SPDX-License-Identifier: MIT */
/*
 * lib/bus: messaging between services and the UI over POSIX message queues.
 *
 * - Each endpoint (bus/types.h) owns two queues: its main queue, which receives one-way
 *   messages, requests, events and replies to asynchronous requests, and a reply queue that
 *   only bus_call() reads.
 * - Messages are at most 64 bytes: an 8-byte header and up to 56 bytes of payload. Payloads
 *   carry ids and paths, never pointers.
 * - Sends never block, except bus_call(), which waits up to its timeout for room and for the
 *   reply. A full queue makes bus_send() and bus_request() fail with -EAGAIN; events and replies
 *   to a full queue are dropped and counted.
 * - Topic subscriptions live in this library's memory, so all endpoints must share one address
 *   space (NuttX's flat build; threads of one process on the host).
 * - Threads: one thread receives on an endpoint (bus_recv/bus_poll); any thread may send, call
 *   or publish through it. Calls through one endpoint are serialised.
 *
 * Errors are negative errno values. NuttX needs message queues (CONFIG_DISABLE_MQUEUE unset) and
 * CONFIG_MQ_MAXMSGSIZE >= 64 (its default is 32).
 */
#ifndef FW89_BUS_BUS_H
#define FW89_BUS_BUS_H

#include <assert.h>
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>

#include "bus/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BUS_MSG_SIZE      64
#define BUS_PAYLOAD_MAX   56
#define BUS_DEPTH_DEFAULT 8 /* messages in a main queue; Linux allows 10 without privileges */
#define BUS_FOREVER       (-1)

enum bus_kind {
	BUS_K_SEND,    /* one-way, no reply */
	BUS_K_REQUEST, /* reply goes to the sender's main queue (bus_request) */
	BUS_K_CALL,    /* reply goes to the sender's reply queue (bus_call) */
	BUS_K_REPLY,
	BUS_K_EVENT, /* published on a topic */
};

struct bus_hdr {
	uint16_t type;  /* enum bus_type */
	uint16_t seq;   /* requests: chosen by the sender; replies: the request's */
	uint8_t sender; /* enum bus_endpoint */
	uint8_t kind;   /* enum bus_kind */
	union {
		int16_t status;    /* replies: 0 or a negative errno */
		uint16_t instance; /* requests: identifies the sender across close/reopen */
	};
};

struct bus_msg {
	struct bus_hdr h;
	alignas(8) uint8_t data[BUS_PAYLOAD_MAX];
};

static_assert(sizeof(struct bus_msg) == BUS_MSG_SIZE, "bus message layout");

struct bus_stats {
	uint32_t sent, received, dropped;
};

struct bus;

/*
 * Sets the prefix of queue names (default "/fw89.", at most 23 characters, starting with "/"
 * and without another "/"). Only before the first bus_open(); the host tests use it to keep
 * parallel runs apart.
 */
int bus_set_prefix(const char *prefix);

/*
 * Opens endpoint ep: creates its queues, replacing any left from an earlier run. depth is the
 * capacity of the main queue (0: BUS_DEPTH_DEFAULT). NULL with errno set on failure (EBUSY if
 * the endpoint is already open).
 */
struct bus *bus_open(enum bus_endpoint ep, unsigned depth);

/* Unsubscribes from every topic, closes and removes the endpoint's queues. */
void bus_close(struct bus *b);

enum bus_endpoint bus_self(const struct bus *b);

int bus_subscribe(struct bus *b, enum bus_topic topic);
int bus_unsubscribe(struct bus *b, enum bus_topic topic);

/* One-way message. -ENOENT if dst isn't open, -EAGAIN if its queue is full. */
int bus_send(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len);

/*
 * Asynchronous request; the reply arrives on this endpoint's main queue as a BUS_K_REPLY
 * message with the returned sequence number. Returns the sequence number (>= 0) or as bus_send.
 */
int bus_request(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len);

/*
 * Synchronous request: waits up to timeout_ms (BUS_FOREVER: no limit) for the reply and stores
 * it in *reply (reply->h.status holds the server's status). Returns the reply's payload length,
 * -ETIMEDOUT, -ENOENT if dst isn't open, or another negative errno. A reply that arrives after
 * its call timed out is discarded by the next call.
 */
int bus_call(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len,
        struct bus_msg *reply, int timeout_ms);

/*
 * Answers req (a BUS_K_REQUEST or BUS_K_CALL message) with status and a payload. -EINVAL for
 * other kinds, -ENOENT if the requester has closed its endpoint. Services
 * answer an unknown request type with -ENOSYS.
 */
int bus_reply(struct bus *b, const struct bus_msg *req, int status, const void *data, size_t len);

/* Sends an event to every endpoint subscribed to topic. Returns how many received it. */
int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len);

/*
 * Receives the next message of the main queue, waiting up to timeout_ms (0: don't wait,
 * BUS_FOREVER: no limit). Returns its payload length, -EAGAIN (nothing and timeout_ms 0) or
 * -ETIMEDOUT.
 */
int bus_recv(struct bus *b, struct bus_msg *msg, int timeout_ms);

/* bus_recv without waiting, for the UI loop: drain until it returns -EAGAIN. */
static inline int bus_poll(struct bus *b, struct bus_msg *msg) {
	return bus_recv(b, msg, 0);
}

/* The main queue as a descriptor for poll(): POLLIN while a message waits for bus_recv(). A
   loop that waits for other descriptors too waits for the bus with them instead of polling it. */
int bus_fd(const struct bus *b);
/* Messages waiting in the main queue, from any thread, without receiving or polling (a poll
   from another thread can take a driver's one waiter slot): the watchdog's look at a client. */
int bus_pending(const struct bus *b);

void bus_get_stats(struct bus *b, struct bus_stats *out);

/* Names from the registry, for logs; "?" when unknown. */
const char *bus_type_name(uint16_t type);
const char *bus_endpoint_name(enum bus_endpoint ep);

#ifdef __cplusplus
}
#endif

#endif
