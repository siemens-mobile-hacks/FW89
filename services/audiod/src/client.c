/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <strings.h>

#include "audiod/audiod.h"

bool audiod_is_midi(const char *path) {
	const char *dot = strrchr(path, '.');

	return dot && (strcasecmp(dot, ".mid") == 0 || strcasecmp(dot, ".midi") == 0 ||
	                  strcasecmp(dot, ".kar") == 0);
}

#ifdef FW89_AUDIOD_FEEDS
#include <pthread.h>
#include "client_claim.h"

/* A bus timeout discards the reply but leaves the request queued. Send a
 * one-use id so a late receiver cannot dereference a released feed or capture. */
struct pending {
	struct pending *next;
	uint16_t type;
	void *object; /* NULL once claimed */
	uint64_t id;
};

static pthread_mutex_t pending_lock = PTHREAD_MUTEX_INITIALIZER;
static struct pending *pending;
static uint64_t serial;

static void *claim(uint16_t type, uint64_t id) {
	void *object = NULL;
	pthread_mutex_lock(&pending_lock);
	for (struct pending *p = pending; p; p = p->next) {
		if (p->id == id && p->type == type && p->object) {
			object = p->object;
			if (type == AUDIOD_REQ_FEED)
				audiod_feed_ref(object);
			else
				audiod_capture_ref(object);
			p->object = NULL;
			break;
		}
	}
	pthread_mutex_unlock(&pending_lock);
	return object;
}

struct audiod_feed *audiod_claim_feed(uint64_t id) {
	return claim(AUDIOD_REQ_FEED, id);
}

struct audiod_capture *audiod_claim_capture(uint16_t type, uint64_t id) {
	return claim(type, id);
}

static int call_object(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	struct audiod_msg wire = {0};
	memcpy(&wire, m, len);
	uint64_t *field = type == AUDIOD_REQ_FEED ? &wire.u.feed.feed : &wire.u.capture.capture;
	void *object = (void *)(uintptr_t)*field;
	if (!object)
		return -EINVAL;
	pthread_mutex_lock(&pending_lock);
	struct pending entry = {.next = pending, .type = type, .object = object, .id = ++serial};
	pending = &entry;
	*field = entry.id;
	pthread_mutex_unlock(&pending_lock);

	int n = bus_call(b, BUS_EP_AUDIOD, type, &wire, len, reply, timeout_ms);
	pthread_mutex_lock(&pending_lock);
	struct pending **link = &pending;
	while (*link != &entry)
		link = &(*link)->next;
	*link = entry.next;
	pthread_mutex_unlock(&pending_lock);
	/* The service may have claimed it before the timeout: ending it stops the sound. */
	if (n < 0) {
		if (type == AUDIOD_REQ_FEED)
			audiod_feed_abort(object);
		else
			audiod_capture_end(object, type == AUDIOD_REQ_CAPTURE_STOP ? 0 : n);
	}
	return n;
}
#endif

int audiod_client_call(struct bus *b, uint16_t type, const struct audiod_msg *m, size_t len,
        struct audiod_status *status, int timeout_ms) {
	struct bus_msg reply;
	int n;
#ifdef FW89_AUDIOD_FEEDS
	if (m && ((type == AUDIOD_REQ_FEED && len == sizeof(m->u.feed)) ||
	                 ((type == AUDIOD_REQ_CAPTURE || type == AUDIOD_REQ_CAPTURE_STOP) &&
	                         len == sizeof(m->u.capture))))
		n = call_object(b, type, m, len, &reply, timeout_ms);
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

static int send_path(struct bus *b, const char *path, unsigned int slot, int timeout_ms) {
	size_t len = strlen(path), off = 0;

	if (len == 0 || len >= AUDIOD_PATH_MAX)
		return -EINVAL;
	while (off < len) {
		size_t k = len - off < AUDIOD_PART_MAX ? len - off : AUDIOD_PART_MAX;
		struct audiod_msg m = {0};

		m.u.part.slot = (uint8_t)slot;
		m.u.part.len = (uint8_t)k;
		m.u.part.offset = (uint16_t)off;
		memcpy(m.u.part.data, path + off, k);
		int err = audiod_client_call(b, AUDIOD_REQ_PATH, &m, sizeof(m.u.part), NULL, timeout_ms);
		if (err)
			return err;
		off += k;
	}
	return 0;
}

int audiod_client_open_slot(struct bus *b, const char *path, const struct audiod_open *open,
        struct audiod_status *status, int timeout_ms) {
	struct audiod_msg m = {.u.open = *open};
	int err = open->slot > 1 ? -EINVAL : send_path(b, path, open->slot, timeout_ms);

	return err ? err
	           : audiod_client_call(b, AUDIOD_REQ_OPEN, &m, sizeof(m.u.open), status, timeout_ms);
}

int audiod_client_ring(struct bus *b, const char *path, unsigned int tone, unsigned int level,
        int loops, unsigned int flags, int timeout_ms) {
	struct audiod_msg m = {.u.ring = {.on = 1,
	                               .tone = (uint8_t)tone,
	                               .level = (uint8_t)level,
	                               .flags = (uint8_t)(flags & ~AUDIOD_RING_FILE),
	                               .loops = (int16_t)loops}};

	if (path && *path) {
		int err = send_path(b, path, AUDIOD_SLOT_RING, timeout_ms);
		if (err == -EBUSY)
			return err;
		if (!err)
			m.u.ring.flags |= AUDIOD_RING_FILE;
	}
	return audiod_client_call(b, AUDIOD_REQ_RING, &m, sizeof(m.u.ring), NULL, timeout_ms);
}
