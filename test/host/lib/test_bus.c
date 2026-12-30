/* SPDX-License-Identifier: MIT */
/*
 * lib/bus: the registry, round trips across threads, timeouts and late replies, asynchronous
 * requests, topic fan-out, full queues and endpoints that are reopened.
 */
#include <errno.h>
#include <mqueue.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "check.h"

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long ms) {
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
	nanosleep(&ts, NULL);
}

/* Registry */

struct entry {
	const char *name;
	unsigned value;
};

#define TYPE_ENTRY(n, v) {#n, v},
static const struct entry types[] = {BUS_TYPES(TYPE_ENTRY)};
#define EP_ENTRY(n, v, q) {q, v},
static const struct entry endpoints[] = {BUS_ENDPOINTS(EP_ENTRY)};
#define TOPIC_ENTRY(n, v) {#n, v},
static const struct entry topics[] = {BUS_TOPICS(TOPIC_ENTRY)};
#define BLOCK_ENTRY(b, owner) {owner, b},
static const struct entry blocks[] = {BUS_BLOCKS(BLOCK_ENTRY)};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static bool prefix_of(const char *name, const char *owner) {
	/* Type names start with their block's owner: MEDIAD_..., SETTINGS_..., TEST_... */
	for (; *owner; owner++, name++) {
		char c = *owner >= 'a' && *owner <= 'z' ? (char)(*owner - 32) : *owner;
		if (*name != c)
			return false;
	}
	return *name == '_';
}

static void test_registry(void) {
	for (size_t i = 0; i < COUNT(types); i++) {
		const struct entry *block = NULL;
		for (size_t j = 0; j < i; j++) {
			if (types[j].value == types[i].value) {
				fprintf(stderr, "type %s reuses 0x%04X\n", types[i].name, types[i].value);
				failures++;
			}
		}
		for (size_t j = 0; j < COUNT(blocks); j++) {
			if (blocks[j].value == types[i].value >> 8)
				block = &blocks[j];
		}
		if (!block || !prefix_of(types[i].name, block->name)) {
			fprintf(stderr, "type %s is outside its owner's block\n", types[i].name);
			failures++;
		}
		CHECK_STR(bus_type_name((uint16_t)types[i].value), types[i].name);
	}
	CHECK_STR(bus_type_name(0x7777), "?");
	for (size_t i = 0; i < COUNT(blocks); i++) {
		for (size_t j = 0; j < i; j++)
			CHECK(blocks[i].value != blocks[j].value);
	}
	for (size_t i = 0; i < COUNT(endpoints); i++) {
		CHECK(endpoints[i].value > 0 && endpoints[i].value < BUS_EP_MAX);
		for (size_t j = 0; j < i; j++) {
			CHECK(endpoints[i].value != endpoints[j].value);
			CHECK(strcmp(endpoints[i].name, endpoints[j].name) != 0);
		}
		CHECK_STR(bus_endpoint_name((enum bus_endpoint)endpoints[i].value), endpoints[i].name);
	}
	CHECK_STR(bus_endpoint_name((enum bus_endpoint)20), "?");
	for (size_t i = 0; i < COUNT(topics); i++) {
		CHECK(topics[i].value < BUS_TOPIC_MAX);
		for (size_t j = 0; j < i; j++)
			CHECK(topics[i].value != topics[j].value);
	}
	/* mediad's numbers are part of its bus API: they must not move. */
	CHECK_INT(MEDIAD_REQ_STATUS, 0x0301);
	CHECK_INT(MEDIAD_REQ_QUEUE_SAVE, 0x030F);
	CHECK_INT(MEDIAD_EVT_LIBRARY, 0x0340);
	CHECK_INT(MEDIAD_EVT_NOW, 0x0341);
}

/* Basics */

static void test_basics(void) {
	struct bus_msg m;
	struct bus *a, *b;

	CHECK_INT(bus_set_prefix("/fw89t"), -EBUSY); /* main() opened an endpoint already */
	CHECK(bus_open(BUS_EP_NONE, 0) == NULL && errno == EINVAL);
	CHECK(bus_open((enum bus_endpoint)20, 0) == NULL && errno == EINVAL);
	a = bus_open(BUS_EP_TEST0, 0);
	CHECK(a != NULL);
	CHECK(bus_open(BUS_EP_TEST0, 0) == NULL && errno == EBUSY);
	CHECK_INT(bus_self(a), BUS_EP_TEST0);

	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, "x", 1), -ENOENT);
	CHECK_INT(bus_send(a, (enum bus_endpoint)20, TEST_CMD_NOTE, "x", 1), -EINVAL);
	CHECK_INT(bus_poll(a, &m), -EAGAIN);

	b = bus_open(BUS_EP_TEST1, 0);
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, "hello", 5), 0);
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, NULL, 0), 0);
	CHECK_INT(bus_poll(b, &m), 5);
	CHECK(memcmp(m.data, "hello", 5) == 0);
	CHECK_INT(m.h.type, TEST_CMD_NOTE);
	CHECK_INT(m.h.sender, BUS_EP_TEST0);
	CHECK_INT(m.h.kind, BUS_K_SEND);
	CHECK_INT(bus_poll(b, &m), 0);
	CHECK_INT(bus_poll(b, &m), -EAGAIN);

	uint8_t big[BUS_PAYLOAD_MAX + 1] = {0};
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, big, sizeof(big)), -EMSGSIZE);
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, big, BUS_PAYLOAD_MAX), 0);
	CHECK_INT(bus_recv(b, &m, 100), BUS_PAYLOAD_MAX);

	/* A one-way message can't be answered. */
	bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, NULL, 0);
	bus_poll(b, &m);
	CHECK_INT(bus_reply(b, &m, 0, NULL, 0), -EINVAL);

	/* bus_recv waits for its timeout, then gives up */
	int64_t t0 = now_ms();
	CHECK_INT(bus_recv(b, &m, 60), -ETIMEDOUT);
	int64_t dt = now_ms() - t0;
	CHECK(dt >= 60 && dt < 500);

	struct bus_stats st;
	bus_get_stats(a, &st);
	CHECK_INT(st.sent, 4);
	bus_get_stats(b, &st);
	CHECK_INT(st.received, 4);

	bus_close(a);
	bus_close(b);
	bus_close(NULL);
}

/* Round trips across threads */

struct server {
	enum bus_endpoint ep;
	struct bus *bus;
	int delay_first_ms; /* answer the first request only after this long */
	int handled;
};

static void *serve(void *arg) {
	struct server *s = arg;
	struct bus_msg m;

	for (;;) {
		int n = bus_recv(s->bus, &m, BUS_FOREVER);
		if (n < 0)
			continue;
		if (m.h.type == TEST_CMD_NOTE)
			return NULL; /* stop */
		if (m.h.type != TEST_REQ_ECHO) {
			bus_reply(s->bus, &m, -ENOSYS, NULL, 0);
			continue;
		}
		if (s->handled++ == 0 && s->delay_first_ms)
			sleep_ms(s->delay_first_ms);
		uint32_t v;
		memcpy(&v, m.data, sizeof(v));
		v = v * 2 + 1;
		bus_reply(s->bus, &m, m.h.sender, &v, sizeof(v));
	}
}

struct client {
	enum bus_endpoint ep;
	struct bus *bus; /* shared, or NULL to open ep */
	int calls, ok;
};

static void *client_run(void *arg) {
	struct client *c = arg;
	struct bus *b = c->bus ? c->bus : bus_open(c->ep, 0);
	struct bus_msg r;

	for (int i = 0; i < c->calls; i++) {
		uint32_t v = (uint32_t)(c->ep * 100000 + i), got;
		int n = bus_call(b, BUS_EP_TEST1, TEST_REQ_ECHO, &v, sizeof(v), &r, 2000);
		memcpy(&got, r.data, sizeof(got));
		if (n == 4 && got == v * 2 + 1 && r.h.status == (int16_t)bus_self(b) &&
		        r.h.kind == BUS_K_REPLY && r.h.sender == BUS_EP_TEST1)
			c->ok++;
	}
	if (!c->bus)
		bus_close(b);
	return NULL;
}

static void stop_server(struct server *s, pthread_t th) {
	struct bus *ctl = bus_open(BUS_EP_TEST3, 0);
	bus_send(ctl, s->ep, TEST_CMD_NOTE, NULL, 0);
	pthread_join(th, NULL);
	bus_close(ctl);
	bus_close(s->bus);
}

static void test_round_trips(void) {
	struct server s = {BUS_EP_TEST1, bus_open(BUS_EP_TEST1, 0), 0, 0};
	pthread_t st, ct[3];

	pthread_create(&st, NULL, serve, &s);

	/* three endpoints in three threads */
	struct client c[3] = {
	        {BUS_EP_TEST0, NULL, 500, 0}, {BUS_EP_TEST2, NULL, 500, 0}, {BUS_EP_UI, NULL, 500, 0}};
	for (int i = 0; i < 3; i++)
		pthread_create(&ct[i], NULL, client_run, &c[i]);
	for (int i = 0; i < 3; i++)
		pthread_join(ct[i], NULL);
	for (int i = 0; i < 3; i++)
		CHECK_INT(c[i].ok, 500);

	/* two threads calling through one endpoint */
	struct bus *shared = bus_open(BUS_EP_TEST0, 0);
	struct client d[2] = {{BUS_EP_TEST0, shared, 300, 0}, {BUS_EP_TEST0, shared, 300, 0}};
	for (int i = 0; i < 2; i++)
		pthread_create(&ct[i], NULL, client_run, &d[i]);
	for (int i = 0; i < 2; i++)
		pthread_join(ct[i], NULL);
	CHECK_INT(d[0].ok + d[1].ok, 600);

	/* an unknown request type is answered with -ENOSYS */
	struct bus_msg r;
	CHECK_INT(bus_call(shared, BUS_EP_TEST1, BUS_REQ_PING, "p", 1, &r, 1000), 0);
	CHECK_INT(r.h.status, -ENOSYS);
	CHECK_INT(bus_call(shared, BUS_EP_TEST2, TEST_REQ_ECHO, NULL, 0, &r, 100), -ENOENT);
	bus_close(shared);
	stop_server(&s, st);
}

/* A receive that waits starts late, as when the service has a higher priority than the caller. */
static bool slow_receive;
static int past_waits; /* waits until a time gone by: on NuttX each lasts until the next tick */
ssize_t __real_mq_timedreceive(
        mqd_t q, char *msg, size_t len, unsigned *prio, const struct timespec *until);
ssize_t __wrap_mq_timedreceive(
        mqd_t q, char *msg, size_t len, unsigned *prio, const struct timespec *until);
ssize_t __wrap_mq_timedreceive(
        mqd_t q, char *msg, size_t len, unsigned *prio, const struct timespec *until) {
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	if (until->tv_sec < now.tv_sec ||
	        (until->tv_sec == now.tv_sec && until->tv_nsec <= now.tv_nsec))
		past_waits++;
	if (slow_receive && until->tv_sec > now.tv_sec)
		nanosleep(&(struct timespec){0, 100000000}, NULL);
	return __real_mq_timedreceive(q, msg, len, prio, until);
}

/* Late replies must leave room for the next call's. */
static void test_late_replies(void) {
	struct server s = {BUS_EP_TEST1, bus_open(BUS_EP_TEST1, 0), 300, 0};
	struct bus *c = bus_open(BUS_EP_TEST0, 0);
	struct bus_msg r;
	pthread_t st;
	uint32_t v = 7, got;

	pthread_create(&st, NULL, serve, &s);
	for (int i = 0; i < 4; i++)
		CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, 20), -ETIMEDOUT);
	nanosleep(&(struct timespec){0, 500000000}, NULL);
	v = 100;
	slow_receive = true;
	CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, 2000), 4);
	slow_receive = false;
	memcpy(&got, r.data, 4);
	CHECK_INT(got, 201);
	bus_close(c);
	stop_server(&s, st);
}

/* A call takes as long as its service does, not until a tick of the clock. */
static void test_no_tick_wait(void) {
	struct server s = {BUS_EP_TEST1, bus_open(BUS_EP_TEST1, 0), 0, 0};
	struct bus *c = bus_open(BUS_EP_TEST0, 0);
	struct bus_msg r;
	pthread_t st;
	uint32_t v = 100;

	pthread_create(&st, NULL, serve, &s);
	past_waits = 0;
	for (int i = 0; i < 100; i++)
		CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, 2000), 4);
	CHECK_INT(past_waits, 0);
	bus_close(c);
	stop_server(&s, st);
}

static void test_timeouts(void) {
	struct server s = {BUS_EP_TEST1, bus_open(BUS_EP_TEST1, 0), 300, 0};
	struct bus *c = bus_open(BUS_EP_TEST0, 0);
	struct bus_msg r;
	pthread_t st;
	uint32_t v = 7, got;

	pthread_create(&st, NULL, serve, &s);

	/* The first reply comes after 300 ms: the call times out at 80 ms. */
	int64_t t0 = now_ms();
	CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, 80), -ETIMEDOUT);
	int64_t dt = now_ms() - t0;
	CHECK(dt >= 80 && dt < 280);

	/* The late reply (15) arrives during the next call and is skipped. */
	v = 100;
	CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, 2000), 4);
	memcpy(&got, r.data, 4);
	CHECK_INT(got, 201);
	CHECK_INT(bus_call(c, BUS_EP_TEST1, TEST_REQ_ECHO, &v, 4, &r, BUS_FOREVER), 4);

	/* A call to an endpoint that never answers. */
	struct bus *mute = bus_open(BUS_EP_TEST2, 0);
	t0 = now_ms();
	CHECK_INT(bus_call(c, BUS_EP_TEST2, TEST_REQ_ECHO, &v, 4, &r, 50), -ETIMEDOUT);
	CHECK(now_ms() - t0 >= 50);
	bus_close(mute);

	bus_close(c);
	stop_server(&s, st);
}

static void *hold_reply_queue(void *arg) {
	struct bus_msg reply;
	int result = bus_call(arg, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0, &reply, 2000);
	return (void *)(intptr_t)result;
}

static void test_shared_timeout(void) {
	struct bus *client = bus_open(BUS_EP_TEST0, 0);
	struct bus *server = bus_open(BUS_EP_TEST1, 0);
	struct bus_msg request, reply;
	pthread_t thread;
	void *result;
	CHECK_INT(pthread_create(&thread, NULL, hold_reply_queue, client), 0);
	/* Receipt proves that the first caller owns the reply queue. Hold its reply. */
	CHECK_INT(bus_recv(server, &request, 1000), 0);
	int64_t start = now_ms();
	CHECK_INT(bus_call(client, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0, &reply, 40), -ETIMEDOUT);
	int64_t elapsed = now_ms() - start;
	CHECK(elapsed >= 40 && elapsed < 1000);
	CHECK_INT(bus_recv(server, &reply, 0), -EAGAIN);
	CHECK_INT(bus_reply(server, &request, 0, NULL, 0), 0);
	CHECK_INT(pthread_join(thread, &result), 0);
	CHECK_INT((intptr_t)result, 0);
	bus_close(client);
	bus_close(server);
}

/* Reopening a destination makes the next send close its stale writer inside delivery. */
static bool delay_close;
int __real_mq_close(mqd_t q);
int __wrap_mq_close(mqd_t q);
int __wrap_mq_close(mqd_t q) {
	if (delay_close) {
		delay_close = false;
		sleep_ms(80);
	}
	return __real_mq_close(q);
}

static void test_delivery_timeout(void) {
	struct bus *client = bus_open(BUS_EP_TEST0, 0);
	struct bus *server = bus_open(BUS_EP_TEST1, 0);
	struct bus_msg m;

	CHECK_INT(bus_send(client, BUS_EP_TEST1, TEST_CMD_NOTE, NULL, 0), 0);
	bus_close(server);
	server = bus_open(BUS_EP_TEST1, 0);
	delay_close = true;
	CHECK_INT(bus_call(client, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0, &m, 40), -ETIMEDOUT);
	CHECK(!delay_close);
	CHECK_INT(bus_poll(server, &m), -EAGAIN);

	/* Zero still gives the caller one immediate send attempt. */
	CHECK_INT(bus_call(client, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0, &m, 0), -ETIMEDOUT);
	CHECK_INT(bus_poll(server, &m), 0);
	CHECK_INT(m.h.kind, BUS_K_CALL);
	CHECK_INT(bus_poll(server, &m), -EAGAIN);
	bus_close(client);
	bus_close(server);
}

static void test_async(void) {
	struct server s = {BUS_EP_TEST1, bus_open(BUS_EP_TEST1, 0), 0, 0};
	struct bus *ui = bus_open(BUS_EP_UI, 0);
	struct bus_msg m;
	pthread_t st;
	int seq[3], seen = 0;

	pthread_create(&st, NULL, serve, &s);
	for (uint32_t i = 0; i < 3; i++) {
		seq[i] = bus_request(ui, BUS_EP_TEST1, TEST_REQ_ECHO, &i, sizeof(i));
		CHECK(seq[i] >= 0);
	}
	CHECK(seq[0] != seq[1] && seq[1] != seq[2]);
	int64_t until = now_ms() + 2000;
	while (seen < 3 && now_ms() < until) {
		if (bus_poll(ui, &m) < 0) {
			sleep_ms(1);
			continue;
		}
		uint32_t got;
		memcpy(&got, m.data, 4);
		CHECK_INT(m.h.kind, BUS_K_REPLY);
		CHECK_INT(m.h.seq, seq[seen]);
		CHECK_INT(got, (uint32_t)seen * 2 + 1);
		seen++;
	}
	CHECK_INT(seen, 3);
	CHECK_INT(bus_request(ui, BUS_EP_TEST2, TEST_REQ_ECHO, NULL, 0), -ENOENT);
	bus_close(ui);
	stop_server(&s, st);
}

static void test_topics(void) {
	struct bus *pub = bus_open(BUS_EP_TEST0, 0);
	struct bus *s1 = bus_open(BUS_EP_TEST1, 0), *s2 = bus_open(BUS_EP_TEST2, 0);
	struct bus *s3 = bus_open(BUS_EP_UI, 0), *other = bus_open(BUS_EP_TEST3, 0);
	struct bus_msg m;

	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, "t", 1), 0);
	CHECK_INT(bus_subscribe(s1, BUS_TOPIC_TEST), 0);
	CHECK_INT(bus_subscribe(s2, BUS_TOPIC_TEST), 0);
	CHECK_INT(bus_subscribe(s3, BUS_TOPIC_TEST), 0);
	CHECK_INT(bus_subscribe(s3, BUS_TOPIC_BATTERY), 0);
	CHECK_INT(bus_subscribe(other, BUS_TOPIC_BATTERY), 0);
	CHECK_INT(bus_subscribe(other, (enum bus_topic)BUS_TOPIC_MAX), -EINVAL);
	CHECK_INT(bus_publish(pub, (enum bus_topic)BUS_TOPIC_MAX, TEST_EVT_TICK, NULL, 0), -EINVAL);

	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, "tick", 4), 3);
	struct bus *subs[3] = {s1, s2, s3};
	for (int i = 0; i < 3; i++) {
		CHECK_INT(bus_poll(subs[i], &m), 4);
		CHECK_INT(m.h.kind, BUS_K_EVENT);
		CHECK_INT(m.h.type, TEST_EVT_TICK);
		CHECK_INT(m.h.sender, BUS_EP_TEST0);
		CHECK_INT(bus_poll(subs[i], &m), -EAGAIN);
	}
	CHECK_INT(bus_poll(other, &m), -EAGAIN);

	CHECK_INT(bus_unsubscribe(s2, BUS_TOPIC_TEST), 0);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, NULL, 0), 2);
	CHECK_INT(bus_poll(s2, &m), -EAGAIN);
	bus_close(s3);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, NULL, 0), 1);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_BATTERY, TEST_EVT_TICK, NULL, 0), 1);

	/* a full subscriber loses events and the publisher counts them */
	struct bus_stats st;
	bus_close(s1);
	s1 = bus_open(BUS_EP_TEST1, 2);
	bus_subscribe(s1, BUS_TOPIC_TEST);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, NULL, 0), 1);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, NULL, 0), 1);
	CHECK_INT(bus_publish(pub, BUS_TOPIC_TEST, TEST_EVT_TICK, NULL, 0), 0);
	bus_get_stats(pub, &st);
	CHECK_INT(st.dropped, 1);
	CHECK_INT(bus_send(pub, BUS_EP_TEST1, TEST_CMD_NOTE, NULL, 0), -EAGAIN);

	/* an asynchronous request to a full queue fails at once; a call waits for room */
	CHECK_INT(bus_request(pub, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0), -EAGAIN);
	int64_t t0 = now_ms();
	CHECK_INT(bus_call(pub, BUS_EP_TEST1, TEST_REQ_ECHO, NULL, 0, &m, 40), -ETIMEDOUT);
	CHECK(now_ms() - t0 >= 40);

	bus_close(pub);
	bus_close(s1);
	bus_close(s2);
	bus_close(other);
}

static void test_reopen(void) {
	struct bus *a = bus_open(BUS_EP_TEST0, 0), *b = bus_open(BUS_EP_TEST1, 0);
	struct bus_msg m;

	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, "1", 1), 0);
	bus_close(b);
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, "2", 1), -ENOENT);
	b = bus_open(BUS_EP_TEST1, 0);
	CHECK_INT(bus_send(a, BUS_EP_TEST1, TEST_CMD_NOTE, "3", 1), 0);
	CHECK_INT(bus_poll(b, &m), 1);
	CHECK_INT(m.data[0], '3');
	CHECK_INT(bus_poll(b, &m), -EAGAIN);

	/* a reply whose sender has gone is reported, not fatal */
	CHECK(bus_request(b, BUS_EP_TEST0, TEST_REQ_ECHO, NULL, 0) >= 0);
	CHECK_INT(bus_poll(a, &m), 0);
	bus_close(b);
	CHECK_INT(bus_reply(a, &m, 0, NULL, 0), -ENOENT);
	b = bus_open(BUS_EP_TEST1, 0);
	CHECK_INT(bus_reply(a, &m, 0, NULL, 0), -ENOENT);
	CHECK_INT(bus_poll(b, &m), -EAGAIN);

	/* The same request to the same service after a reopen has a fresh reply queue.
	 * The old timed-out call must not be able to satisfy the new one. */
	struct bus_msg reply;
	bus_close(b);
	b = bus_open(BUS_EP_TEST1, 0);
	CHECK_INT(bus_call(b, BUS_EP_TEST0, TEST_REQ_ECHO, NULL, 0, &reply, 5), -ETIMEDOUT);
	CHECK_INT(bus_poll(a, &m), 0);
	bus_close(b);
	b = bus_open(BUS_EP_TEST1, 0);
	CHECK_INT(bus_reply(a, &m, 0, NULL, 0), -ENOENT);
	CHECK_INT(bus_call(b, BUS_EP_TEST0, TEST_REQ_ECHO, NULL, 0, &reply, 5), -ETIMEDOUT);
	CHECK_INT(bus_poll(a, &m), 0);
	bus_close(b);
	bus_close(a);
}

int main(void) {
	char prefix[24];

	CHECK_INT(bus_set_prefix("fw89"), -EINVAL);
	CHECK_INT(bus_set_prefix("/a/b"), -EINVAL);
	CHECK_INT(bus_set_prefix("/"), -EINVAL);
	snprintf(prefix, sizeof(prefix), "/fw89t%d.", (int)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	struct bus *first = bus_open(BUS_EP_TEST3, 0);
	CHECK(first != NULL);
	if (!first) {
		perror("bus_open (are POSIX message queues available?)");
		return 1;
	}
	bus_close(first);

	test_registry();
	test_basics();
	test_round_trips();
	test_timeouts();
	test_shared_timeout();
	test_delivery_timeout();
	test_late_replies();
	test_no_tick_wait();
	test_async();
	test_topics();
	test_reopen();
	return check_result("test_bus");
}
