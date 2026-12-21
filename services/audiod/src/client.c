/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>

#include "audiod/audiod.h"

#ifdef FW89_AUDIOD_FEEDS
#include <pthread.h>
#include "feed_request.h"

/* A bus timeout discards the reply but leaves the request queued. Send a
 * one-use id so a late receiver cannot dereference a released writer. */
struct pending_feed {
	struct pending_feed *next;
	struct audiod_feed *feed;
	uint64_t id;
};

static pthread_mutex_t pending_lock = PTHREAD_MUTEX_INITIALIZER;
static struct pending_feed *pending;
static uint64_t serial;

struct audiod_feed *audiod_claim_feed(uint64_t id) {
	struct audiod_feed *feed = NULL;
	pthread_mutex_lock(&pending_lock);
	for (struct pending_feed *p = pending; p; p = p->next) {
		if (p->id == id && p->feed) {
			feed = p->feed;
			audiod_feed_ref(feed);
			p->feed = NULL;
			break;
		}
	}
	pthread_mutex_unlock(&pending_lock);
	return feed;
}

static int call_feed(struct bus *b, const struct audiod_msg *m, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	struct audiod_feed *feed = (struct audiod_feed *)(uintptr_t)m->u.feed.feed;
	if (!feed)
		return -EINVAL;
	struct audiod_msg wire = {0};
	memcpy(&wire, m, len);
	pthread_mutex_lock(&pending_lock);
	struct pending_feed entry = {.next = pending, .feed = feed, .id = ++serial};
	pending = &entry;
	wire.u.feed.feed = entry.id;
	pthread_mutex_unlock(&pending_lock);

	int n = bus_call(b, BUS_EP_AUDIOD, AUDIOD_REQ_FEED, &wire, len, reply, timeout_ms);
	pthread_mutex_lock(&pending_lock);
	struct pending_feed **link = &pending;
	while (*link != &entry)
		link = &(*link)->next;
	*link = entry.next;
	pthread_mutex_unlock(&pending_lock);
	if (n < 0)
		audiod_feed_abort(feed);
	return n;
}
#endif

int audiod_client_call(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *status, int timeout_ms) {
	struct bus_msg reply;
	int n;
#ifdef FW89_AUDIOD_FEEDS
	if (type == AUDIOD_REQ_FEED && m && len == sizeof(m->u.feed))
		n = call_feed(b, m, len, &reply, timeout_ms);
	else
#endif
		n = bus_call(b, BUS_EP_AUDIOD, type, m, m ? len : 0, &reply, timeout_ms);

	if (n < 0)
		return n;
	if (status && reply.h.status == 0 && (size_t)n >= sizeof(*status))
		memcpy(status, reply.data, sizeof(*status));
	return reply.h.status;
}

int audiod_client_open(struct bus *b, const char *path, unsigned int slot, uint32_t start_ms,
        int play, int timeout_ms) {
	if (slot > 1)
		return -EINVAL;
	struct audiod_open open = {.slot = (uint8_t)slot, .play = play != 0};
	if (!slot)
		open.start_ms = start_ms;
	return audiod_client_open_slot(b, path, &open, NULL, timeout_ms);
}

int audiod_client_open_slot(struct bus *b, const char *path, const struct audiod_open *open,
        struct audiod_status *status, int timeout_ms) {
	size_t len = strlen(path), off = 0;
	unsigned int slot = open->slot;
	struct audiod_msg m;
	int err;

	if (len == 0 || len >= AUDIOD_PATH_MAX || slot > 1)
		return -EINVAL;
	while (off < len) {
		size_t k = len - off < AUDIOD_PART_MAX ? len - off : AUDIOD_PART_MAX;

		memset(&m, 0, sizeof(m));
		m.u.part.slot = (uint8_t)slot;
		m.u.part.len = (uint8_t)k;
		m.u.part.offset = (uint16_t)off;
		memcpy(m.u.part.data, path + off, k);
		err = audiod_client_call(b, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL, timeout_ms);
		if (err)
			return err;
		off += k;
	}
	memset(&m, 0, sizeof(m));
	m.u.open = *open;
	return audiod_client_call(b, AUDIOD_REQ_OPEN, &m, sizeof(m.u.open), status, timeout_ms);
}
