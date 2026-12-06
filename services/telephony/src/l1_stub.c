/* SPDX-License-Identifier: MIT */
/*
 * A stand-in for layer 1 until platform/gsm-l1 exists (S8.3): it answers L1CTL_RESET_REQ and
 * reports every power measurement as no signal, so that layer23 starts, scans and finds no cell.
 * Requests are answered from the stub's own thread, as a real L1 worker would, and a scan takes
 * PM_SCAN_MS so that layer23 doesn't spin. Each message type is logged the first time:
 *   telephony: l1ctl <type>
 * Requests beyond QUEUE_LEN are dropped and counted (l1_stub_dropped()).
 */
#include <arpa/inet.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <l1ctl_proto.h>
#include <osmo_l1ctl_inproc.h>

#include "l1_stub.h"

#define MSG_MAX 256
#define QUEUE_LEN 4
#define PM_SCAN_MS 1000

struct req {
	size_t len;
	uint8_t msg[MSG_MAX];
};

static uint32_t seen[64];
static uint32_t dropped;
static struct req queue[QUEUE_LEN];
static unsigned head, count;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;

static void reply(uint8_t type, uint8_t flags, const void *data, size_t len) {
	uint8_t msg[MSG_MAX];
	struct l1ctl_hdr *h = (struct l1ctl_hdr *)msg;

	memset(h, 0, sizeof(*h));
	h->msg_type = type;
	h->flags = flags;
	memcpy(msg + sizeof(*h), data, len);
	osmo_l1ctl_inproc_rx(msg, sizeof(*h) + len);
}

static void pm_conf(const struct l1ctl_pm_req *req) {
	struct l1ctl_pm_conf pm[(MSG_MAX - sizeof(struct l1ctl_hdr)) / sizeof(struct l1ctl_pm_conf)];
	uint16_t from = ntohs(req->range.band_arfcn_from), to = ntohs(req->range.band_arfcn_to);
	struct timespec scan = {PM_SCAN_MS / 1000, (PM_SCAN_MS % 1000) * 1000000L};
	size_t n = 0;

	nanosleep(&scan, NULL);
	for (uint32_t a = from; a <= to; a++) {
		pm[n].band_arfcn = htons((uint16_t)a);
		pm[n].pm[0] = pm[n].pm[1] = 0;
		n++;
		if (n == sizeof(pm) / sizeof(pm[0]) || a == to) {
			reply(L1CTL_PM_CONF, a == to ? L1CTL_F_DONE : 0, pm, n * sizeof(pm[0]));
			n = 0;
		}
	}
}

static void handle(const uint8_t *msg, size_t len) {
	const struct l1ctl_hdr *h = (const struct l1ctl_hdr *)msg;

	if (h->msg_type == L1CTL_RESET_REQ && len >= sizeof(*h) + sizeof(struct l1ctl_reset))
		reply(L1CTL_RESET_CONF, 0, msg + sizeof(*h), sizeof(struct l1ctl_reset));
	else if (h->msg_type == L1CTL_PM_REQ && len >= sizeof(*h) + sizeof(struct l1ctl_pm_req))
		pm_conf((const struct l1ctl_pm_req *)(msg + sizeof(*h)));
}

static void *stub_thread(void *arg) {
	struct req r;

	(void)arg;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (count == 0)
			pthread_cond_wait(&cond, &lock);
		r = queue[head];
		head = (head + 1) % QUEUE_LEN;
		count--;
		pthread_mutex_unlock(&lock);
		handle(r.msg, r.len);
	}
	return NULL;
}

/* Runs in layer23's thread: only queue the request. */
static int sink(void *data, const uint8_t *msg, size_t len) {
	const struct l1ctl_hdr *h = (const struct l1ctl_hdr *)msg;

	(void)data;
	if (len < sizeof(*h) || len > MSG_MAX)
		return 0;
	if (h->msg_type < sizeof(seen) / sizeof(seen[0]) && seen[h->msg_type]++ == 0) {
		printf("telephony: l1ctl %u\n", h->msg_type);
		fflush(stdout);
	}
	pthread_mutex_lock(&lock);
	if (count == QUEUE_LEN) {
		dropped++;
	} else {
		struct req *r = &queue[(head + count) % QUEUE_LEN];
		r->len = len;
		memcpy(r->msg, msg, len);
		count++;
		pthread_cond_signal(&cond);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

uint32_t l1_stub_dropped(void) {
	uint32_t n;

	pthread_mutex_lock(&lock);
	n = dropped;
	pthread_mutex_unlock(&lock);
	return n;
}

int l1_stub_start(void) {
	pthread_t tid;
	int ret = pthread_create(&tid, NULL, stub_thread, NULL);

	if (ret != 0)
		return -ret;
	pthread_detach(tid);
	osmo_l1ctl_inproc_set_sink(sink, NULL);
	return 0;
}
