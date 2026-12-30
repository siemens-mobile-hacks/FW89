/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bus/bus.h"

#define PREFIX_MAX    24
#define QNAME_MAX     48
#define REPLY_DEPTH   4
#define FULL_RETRY_NS 2000000L

enum {
	Q_MAIN,
	Q_REPLY
};

struct dst {
	mqd_t q;
	uint32_t incarnation;
	bool open;
};

struct bus {
	uint8_t ep;
	mqd_t rx, rx_nb, rx_reply, rx_reply_nb;
	pthread_mutex_t lock; /* dst[], seq, stats */
	pthread_mutex_t call_lock;
	uint16_t seq, instance;
	struct bus_stats stats;
	struct dst dst[BUS_EP_MAX][2];
};

static struct {
	pthread_mutex_t lock;
	char prefix[PREFIX_MAX];
	bool started;
	uint32_t open_mask;
	uint32_t incarnation[BUS_EP_MAX];
	uint32_t subs[BUS_TOPIC_MAX];
} g = {PTHREAD_MUTEX_INITIALIZER, "/fw89.", false, 0, {0}, {0}};

#define BUS_NAME_CASE(name, value, qname) \
	case value:                           \
		return qname;

static const char *queue_name(unsigned ep) {
	switch (ep) {
		BUS_ENDPOINTS(BUS_NAME_CASE)
		default:
			return NULL;
	}
}

const char *bus_endpoint_name(enum bus_endpoint ep) {
	const char *n = queue_name(ep);
	return n ? n : "?";
}

#define BUS_TYPE_CASE(name, value) \
	case value:                    \
		return #name;

const char *bus_type_name(uint16_t type) {
	switch (type) {
		BUS_TYPES(BUS_TYPE_CASE)
		default:
			return "?";
	}
}

static void make_name(char *out, unsigned ep, int which) {
	snprintf(out, QNAME_MAX, "%s%s%s", g.prefix, queue_name(ep), which == Q_REPLY ? ".r" : "");
}

int bus_set_prefix(const char *prefix) {
	size_t n = strlen(prefix);
	int r = 0;

	if (n < 2 || n >= PREFIX_MAX || prefix[0] != '/' || strchr(prefix + 1, '/'))
		return -EINVAL;
	pthread_mutex_lock(&g.lock);
	if (g.started)
		r = -EBUSY;
	else
		memcpy(g.prefix, prefix, n + 1);
	pthread_mutex_unlock(&g.lock);
	return r;
}

static mqd_t create_queue(const char *name, long depth, int flags) {
	struct mq_attr attr = {0};

	attr.mq_maxmsg = depth;
	attr.mq_msgsize = BUS_MSG_SIZE;
	mq_unlink(name);
	return mq_open(name, O_RDONLY | O_CREAT | O_EXCL | flags, 0600, &attr);
}

struct bus *bus_open(enum bus_endpoint ep, unsigned depth) {
	char name[QNAME_MAX] = "", rname[QNAME_MAX] = "";
	struct bus *b;
	int err = 0;

	if (ep >= BUS_EP_MAX || !queue_name(ep)) {
		errno = EINVAL;
		return NULL;
	}
	b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;
	b->ep = (uint8_t)ep;
	b->rx = b->rx_nb = b->rx_reply = b->rx_reply_nb = (mqd_t)-1;
	pthread_mutex_init(&b->lock, NULL);
	pthread_mutex_init(&b->call_lock, NULL);

	pthread_mutex_lock(&g.lock);
	g.started = true;
	if (g.open_mask & (1u << ep)) {
		err = EBUSY;
		goto out;
	}
	make_name(name, ep, Q_MAIN);
	make_name(rname, ep, Q_REPLY);
	b->rx = create_queue(name, depth ? (long)depth : BUS_DEPTH_DEFAULT, 0);
	if (b->rx == (mqd_t)-1) {
		err = errno;
		goto out;
	}
	b->rx_nb = mq_open(name, O_RDONLY | O_NONBLOCK);
	b->rx_reply = create_queue(rname, REPLY_DEPTH, 0);
	if (b->rx_nb != (mqd_t)-1 && b->rx_reply != (mqd_t)-1)
		b->rx_reply_nb = mq_open(rname, O_RDONLY | O_NONBLOCK);
	if (b->rx_reply_nb == (mqd_t)-1) {
		err = errno;
		goto out;
	}
	g.open_mask |= 1u << ep;
	b->instance = (uint16_t)++g.incarnation[ep];
out:
	pthread_mutex_unlock(&g.lock);
	if (err) {
		if (b->rx != (mqd_t)-1) {
			mq_close(b->rx);
			mq_unlink(name);
		}
		if (b->rx_nb != (mqd_t)-1)
			mq_close(b->rx_nb);
		if (b->rx_reply != (mqd_t)-1) {
			mq_close(b->rx_reply);
			mq_unlink(rname);
		}
		pthread_mutex_destroy(&b->lock);
		pthread_mutex_destroy(&b->call_lock);
		free(b);
		errno = err;
		return NULL;
	}
	return b;
}

void bus_close(struct bus *b) {
	char name[QNAME_MAX], rname[QNAME_MAX];

	if (!b)
		return;
	pthread_mutex_lock(&g.lock);
	g.open_mask &= ~(1u << b->ep);
	for (unsigned t = 0; t < BUS_TOPIC_MAX; t++)
		g.subs[t] &= ~(1u << b->ep);
	make_name(name, b->ep, Q_MAIN);
	make_name(rname, b->ep, Q_REPLY);
	mq_unlink(name);
	mq_unlink(rname);
	pthread_mutex_unlock(&g.lock);

	for (unsigned d = 0; d < BUS_EP_MAX; d++) {
		for (int w = 0; w < 2; w++) {
			if (b->dst[d][w].open)
				mq_close(b->dst[d][w].q);
		}
	}
	mq_close(b->rx);
	mq_close(b->rx_nb);
	mq_close(b->rx_reply);
	mq_close(b->rx_reply_nb);
	pthread_mutex_destroy(&b->lock);
	pthread_mutex_destroy(&b->call_lock);
	free(b);
}

enum bus_endpoint bus_self(const struct bus *b) {
	return (enum bus_endpoint)b->ep;
}

static int set_sub(struct bus *b, enum bus_topic topic, bool on) {
	if ((unsigned)topic >= BUS_TOPIC_MAX)
		return -EINVAL;
	pthread_mutex_lock(&g.lock);
	if (on)
		g.subs[topic] |= 1u << b->ep;
	else
		g.subs[topic] &= ~(1u << b->ep);
	pthread_mutex_unlock(&g.lock);
	return 0;
}

int bus_subscribe(struct bus *b, enum bus_topic topic) {
	return set_sub(b, topic, true);
}

int bus_unsubscribe(struct bus *b, enum bus_topic topic) {
	return set_sub(b, topic, false);
}

static int64_t mono_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* POSIX timed waits use CLOCK_REALTIME, which jumps when the clock is set. Retry an early
 * timeout after a forward jump against the original monotonic deadline. */
static struct timespec realtime_deadline(int64_t deadline) {
	int64_t left = deadline - mono_ms();
	struct timespec ts;
	if (left < 0)
		left = 0;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += (time_t)(left / 1000);
	ts.tv_nsec += (long)(left % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	return ts;
}

static int lock_until(pthread_mutex_t *lock, int64_t deadline) {
	if (deadline < 0)
		return -pthread_mutex_lock(lock);
	int r = pthread_mutex_trylock(lock);
	if (r != EBUSY)
		return -r;
	while (mono_ms() < deadline) {
		struct timespec ts = realtime_deadline(deadline);
		r = pthread_mutex_timedlock(lock, &ts);
		if (r != ETIMEDOUT)
			return -r;
	}
	return -ETIMEDOUT;
}

/* Sends without blocking to dst's main or reply queue. Called with b->lock held. */
static int deliver_locked(struct bus *b, unsigned dst, int which, const struct bus_msg *m,
        size_t len, const struct bus_msg *req, int64_t deadline) {
	struct dst *d = &b->dst[dst][which];
	uint32_t inc;
	bool up;

	int r = lock_until(&g.lock, deadline);
	if (r)
		return r;
	up = (g.open_mask >> dst) & 1;
	inc = g.incarnation[dst];
	if (!up || (req && req->h.instance != (uint16_t)inc)) {
		pthread_mutex_unlock(&g.lock);
		return -ENOENT;
	}
	/* Pin the queue name until open. A close/reopen after that cannot redirect the send. */
	if (d->open && d->incarnation != inc) {
		mq_close(d->q);
		d->open = false;
	}
	if (!d->open) {
		char name[QNAME_MAX];
		make_name(name, dst, which);
		d->q = mq_open(name, O_WRONLY | O_NONBLOCK);
		if (d->q == (mqd_t)-1) {
			int err = errno;
			pthread_mutex_unlock(&g.lock);
			return -err;
		}
		d->open = true;
		d->incarnation = inc;
	}
	pthread_mutex_unlock(&g.lock);
	/* Lock contention or opening a new writer may have used up the call's budget. */
	if (deadline > 0 && mono_ms() >= deadline)
		return -ETIMEDOUT;
	if (mq_send(d->q, (const char *)m, sizeof(m->h) + len, 0) < 0)
		return errno == EAGAIN ? -EAGAIN : -errno;
	b->stats.sent++;
	return 0;
}

static int deliver(struct bus *b, unsigned dst, int which, const struct bus_msg *m, size_t len,
        const struct bus_msg *req, int64_t deadline) {
	int r = lock_until(&b->lock, deadline);
	if (r)
		return r;
	r = deliver_locked(b, dst, which, m, len, req, deadline);
	pthread_mutex_unlock(&b->lock);
	return r;
}

static int build(struct bus *b, struct bus_msg *m, uint16_t type, uint8_t kind, const void *data,
        size_t len, int64_t deadline) {
	if (len > BUS_PAYLOAD_MAX || (len && !data))
		return -EMSGSIZE;
	memset(&m->h, 0, sizeof(m->h));
	m->h.type = type;
	m->h.sender = b->ep;
	m->h.kind = kind;
	if (kind == BUS_K_REQUEST || kind == BUS_K_CALL) {
		int r = lock_until(&b->lock, deadline);
		if (r)
			return r;
		m->h.seq = ++b->seq;
		m->h.instance = b->instance;
		pthread_mutex_unlock(&b->lock);
	}
	if (len)
		memcpy(m->data, data, len);
	return 0;
}

static bool valid_dst(unsigned dst) {
	return dst < BUS_EP_MAX && queue_name(dst);
}

int bus_send(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len) {
	struct bus_msg m;
	int r;

	if (!valid_dst(dst))
		return -EINVAL;
	r = build(b, &m, type, BUS_K_SEND, data, len, BUS_FOREVER);
	return r ? r : deliver(b, dst, Q_MAIN, &m, len, NULL, BUS_FOREVER);
}

int bus_request(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len) {
	struct bus_msg m;
	int r;

	if (!valid_dst(dst))
		return -EINVAL;
	r = build(b, &m, type, BUS_K_REQUEST, data, len, BUS_FOREVER);
	if (!r)
		r = deliver(b, dst, Q_MAIN, &m, len, NULL, BUS_FOREVER);
	return r ? r : m.h.seq;
}

int bus_reply(struct bus *b, const struct bus_msg *req, int status, const void *data, size_t len) {
	struct bus_msg m;
	int r;

	if (req->h.kind != BUS_K_REQUEST && req->h.kind != BUS_K_CALL)
		return -EINVAL;
	if (!valid_dst(req->h.sender))
		return -EINVAL;
	r = build(b, &m, req->h.type, BUS_K_REPLY, data, len, BUS_FOREVER);
	if (r)
		return r;
	m.h.seq = req->h.seq;
	m.h.status = (int16_t)status;
	r = deliver(b, req->h.sender, req->h.kind == BUS_K_CALL ? Q_REPLY : Q_MAIN, &m, len, req,
	        BUS_FOREVER);
	if (r == -EAGAIN) {
		pthread_mutex_lock(&b->lock);
		b->stats.dropped++;
		pthread_mutex_unlock(&b->lock);
	}
	return r;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	struct bus_msg m;
	uint32_t subs;
	int r, n = 0;

	if ((unsigned)topic >= BUS_TOPIC_MAX)
		return -EINVAL;
	r = build(b, &m, type, BUS_K_EVENT, data, len, BUS_FOREVER);
	if (r)
		return r;
	pthread_mutex_lock(&g.lock);
	subs = g.subs[topic];
	pthread_mutex_unlock(&g.lock);
	pthread_mutex_lock(&b->lock);
	for (unsigned d = 0; d < BUS_EP_MAX; d++) {
		if (!((subs >> d) & 1))
			continue;
		if (deliver_locked(b, d, Q_MAIN, &m, len, NULL, BUS_FOREVER) == 0)
			n++;
		else
			b->stats.dropped++;
	}
	pthread_mutex_unlock(&b->lock);
	return n;
}

static ssize_t receive(mqd_t q, struct bus_msg *m, int64_t deadline) {
	for (;;) {
		ssize_t r;
		if (deadline < 0) {
			r = mq_receive(q, (char *)m, BUS_MSG_SIZE, NULL);
		} else {
			struct timespec ts = realtime_deadline(deadline);
			r = mq_timedreceive(q, (char *)m, BUS_MSG_SIZE, NULL, &ts);
		}
		if (r >= 0)
			return r;
		if (errno == EINTR)
			continue;
		if (errno == ETIMEDOUT && mono_ms() < deadline)
			continue;
		return -errno;
	}
}

static int64_t deadline_of(int timeout_ms) {
	/* Zero permits one immediate attempt. Negative timeouts wait indefinitely. */
	return timeout_ms <= 0 ? timeout_ms : mono_ms() + timeout_ms;
}

int bus_recv(struct bus *b, struct bus_msg *msg, int timeout_ms) {
	for (;;) {
		ssize_t r;
		if (timeout_ms == 0) {
			do
				r = mq_receive(b->rx_nb, (char *)msg, BUS_MSG_SIZE, NULL);
			while (r < 0 && errno == EINTR);
			if (r < 0)
				return -errno;
		} else {
			r = receive(b->rx, msg, deadline_of(timeout_ms));
			if (r < 0)
				return (int)r;
		}
		if ((size_t)r < sizeof(msg->h))
			continue;
		pthread_mutex_lock(&b->lock);
		b->stats.received++;
		pthread_mutex_unlock(&b->lock);
		return (int)((size_t)r - sizeof(msg->h));
	}
}

int bus_fd(const struct bus *b) {
	return (int)b->rx_nb;
}

int bus_pending(const struct bus *b) {
	struct mq_attr attr;

	return mq_getattr(b->rx_nb, &attr) < 0 ? 0 : (int)attr.mq_curmsgs;
}

static int send_call(
        struct bus *b, unsigned dst, const struct bus_msg *m, size_t len, int64_t deadline) {
	for (;;) {
		int r = deliver(b, dst, Q_MAIN, m, len, NULL, deadline);
		if (r != -EAGAIN)
			return r;
		if (deadline >= 0 && mono_ms() >= deadline)
			return -ETIMEDOUT;
		nanosleep(&(struct timespec){0, FULL_RETRY_NS}, NULL);
		if (deadline >= 0 && mono_ms() >= deadline)
			return -ETIMEDOUT;
	}
}

int bus_call(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	int64_t deadline = deadline_of(timeout_ms);
	struct bus_msg m;
	int r;

	if (!valid_dst(dst))
		return -EINVAL;
	/* Ownership of the reply queue shares the deadline with delivery and receipt. */
	r = lock_until(&b->call_lock, deadline);
	if (r)
		return r;
	r = build(b, &m, type, BUS_K_CALL, data, len, deadline);
	/* Late replies to calls that timed out would leave the answer no room, when the service runs
	 * before this thread receives. A receive with a deadline that has passed would sleep until
	 * NuttX's next tick, in every call. */
	while (r == 0 && (mq_receive(b->rx_reply_nb, (char *)reply, BUS_MSG_SIZE, NULL) >= 0 ||
	                         errno == EINTR)) {
	}
	if (r == 0 && deadline > 0 && mono_ms() >= deadline)
		r = -ETIMEDOUT;
	if (r == 0)
		r = send_call(b, dst, &m, len, deadline);
	while (r == 0) {
		ssize_t n = receive(b->rx_reply, reply, deadline);
		if (n < 0) {
			r = (int)n;
			break;
		}
		/* Anything else is a late reply to an earlier call that timed out. */
		if ((size_t)n >= sizeof(reply->h) && reply->h.seq == m.h.seq && reply->h.sender == dst &&
		        reply->h.type == type) {
			pthread_mutex_lock(&b->lock);
			b->stats.received++;
			pthread_mutex_unlock(&b->lock);
			pthread_mutex_unlock(&b->call_lock);
			return (int)((size_t)n - sizeof(reply->h));
		}
	}
	pthread_mutex_unlock(&b->call_lock);
	return r;
}

void bus_get_stats(struct bus *b, struct bus_stats *out) {
	pthread_mutex_lock(&b->lock);
	*out = b->stats;
	pthread_mutex_unlock(&b->lock);
}
