/* SPDX-License-Identifier: MIT */
/*
 * The registration as the UI shows it (telephony/telephony.h): layer23's state
 * (osmo_l23_status()) twice a second, published on the bus whenever it changes.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <bus/bus.h>
#include <osmo_l23_sim.h>
#include <osmo_l23_status.h>
#include <telephony/telephony.h>

#include "status.h"

#define POLL_US 500000

static struct telephony_status last;
static bool have_last;
static struct bus *bus;

int telephony_status(struct telephony_status *out) {
	struct l23_status l23;
	int ret = osmo_l23_status(&l23);

	if (ret != 0)
		return ret;
	out->registration = l23.registration;
	out->signal = l23.signal;
	memcpy(out->operator, l23.operator, sizeof(out->operator));
	return 0;
}

void telephony_pin_result(uint8_t result, uint8_t tries) {
	struct telephony_pin_result r = {result, tries};
	static const char *const names[] = {"ok", "wrong", "blocked"};

	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PIN, &r, sizeof(r));
	printf("telephony: pin %s (%u tries)\n", names[result], tries);
}

static void publish(const struct telephony_status *now) {
	static const char *const names[] = {"off", "searching", "unregistered", "registered",
	                                    "roaming", "pin required"};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_STATUS, now, sizeof(*now));
	last = *now;
	have_last = true;
	printf("telephony: %s %s signal %u\n", names[now->registration],
	       now->operator[0] ? now->operator : "-", now->signal);
}

static void pin_request(const struct bus_msg *req) {
	const struct telephony_pin *p = (const struct telephony_pin *)req->data;
	struct telephony_status now;
	size_t n = strnlen(p->pin, sizeof(p->pin));
	int ret;

	if (telephony_status(&now) != 0) {
		ret = -ENOTCONN;
	} else if (now.registration != TELEPHONY_PIN_REQUIRED) {
		ret = -EBUSY;
	} else {
		ret = n < sizeof(p->pin) ? osmo_l23_sim_pin(p->pin) : -EINVAL;
	}
	bus_reply(bus, req, ret, NULL, 0);
}

/* Polls the registration every POLL_US, answering PIN requests in between. */
static void *status_thread(void *arg) {
	(void)arg;
	bus = bus_open(BUS_EP_TELEPHONY, 4);
	for (;;) {
		struct telephony_status now;
		struct bus_msg msg;
		int len;

		while ((len = bus ? bus_recv(bus, &msg, 0) : -ENOTCONN) >= 0) {
			if (msg.h.type == TELEPHONY_REQ_PIN)
				pin_request(&msg);
		}
		if (telephony_status(&now) == 0 && bus &&
		    (!have_last || memcmp(&now, &last, sizeof(now)) != 0))
			publish(&now);
		usleep(POLL_US);
	}
	return NULL;
}

int telephony_status_start(void) {
	pthread_t tid;
	pthread_attr_t attr;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	int ret = -pthread_create(&tid, &attr, status_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(tid);
	return ret;
}
