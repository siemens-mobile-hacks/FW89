/* SPDX-License-Identifier: MIT */
/*
 * The registration and the call as the UI shows them (telephony/telephony.h): layer23's state
 * (osmo_l23_status(), osmo_l23_call_status()) twice a second, published on the bus whenever it
 * changes; the PIN and call requests are answered in between.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <bus/bus.h>
#include <osmo_l23_call.h>
#include <osmo_l23_sim.h>
#include <osmo_l23_status.h>
#include <telephony/telephony.h>

#include "l1.h"
#include "status.h"

#define POLL_US 500000

static struct telephony_status last;
static bool have_last;
static struct telephony_call last_call;
static bool have_last_call;
static struct bus *bus;

int telephony_status(struct telephony_status *out) {
	struct l23_status l23;
	int ret = osmo_l23_status(&l23);

	if (ret != 0)
		return ret;
	out->registration = l23.registration;
	out->signal = l23.signal;
	memcpy(out->operator, l23.operator, sizeof(out->operator));
	memcpy(out->msisdn, l23.msisdn, sizeof(out->msisdn));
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
	printf("telephony: %s %s signal %u%s%s\n", names[now->registration],
	       now->operator[0] ? now->operator : "-", now->signal,
	       now->msisdn[0] ? " number " : "", now->msisdn);
}

/* The call, as the port's plain data. -ENOTCONN when no app runs. */
int telephony_call(struct telephony_call *out) {
	struct l23_call l23;
	int ret = osmo_l23_call_status(&l23);

	if (ret != 0)
		return ret;
	out->state = l23.state;
	out->dir = l23.dir;
	out->cause = l23.cause;
	memcpy(out->number, l23.number, sizeof(out->number));
	return 0;
}

static void publish_call(const struct telephony_call *now) {
	static const char *const names[] = {"none", "dialing", "alerting", "incoming", "active",
	                                    "held", "ended"};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_CALL, now, sizeof(*now));
	if (now->state == TELEPHONY_CALL_ENDED)
		printf("telephony: call ended (cause %u) %s\n", now->cause, now->number);
	else if (now->state != TELEPHONY_CALL_NONE)
		printf("telephony: call %s %s %s\n", now->dir ? "incoming" : "outgoing",
		       names[now->state], now->number[0] ? now->number : "-");
	last_call = *now;
	have_last_call = true;
}

static void call_request(const struct bus_msg *req) {
	const struct telephony_call_req *c = (const struct telephony_call_req *)req->data;
	int ret;

	switch (c->op) {
	case TELEPHONY_CALL_DIAL:
		ret = osmo_l23_call_dial(c->text);
		break;
	case TELEPHONY_CALL_ANSWER:
		ret = osmo_l23_call_answer();
		break;
	case TELEPHONY_CALL_HANGUP:
		ret = osmo_l23_call_hangup();
		break;
	case TELEPHONY_CALL_REJECT:
		ret = osmo_l23_call_reject();
		break;
	case TELEPHONY_CALL_CLEAR:
		ret = osmo_l23_call_clear();
		break;
	case TELEPHONY_CALL_DTMF:
		ret = osmo_l23_call_dtmf(c->text);
		break;
	default:
		ret = -EINVAL;
	}
	bus_reply(bus, req, ret, NULL, 0);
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

/* Polls the registration and the call every POLL_US, answering requests in between. */
static void *status_thread(void *arg) {
	(void)arg;
	bus = bus_open(BUS_EP_TELEPHONY, 4);
	for (;;) {
		struct telephony_status now;
		struct telephony_call call;
		struct bus_msg msg;
		int len;

		while ((len = bus ? bus_recv(bus, &msg, 0) : -ENOTCONN) >= 0) {
			if (msg.h.type == TELEPHONY_REQ_PIN)
				pin_request(&msg);
			else if (msg.h.type == TELEPHONY_REQ_CALL)
				call_request(&msg);
		}
		if (telephony_status(&now) == 0 && bus &&
		    (!have_last || memcmp(&now, &last, sizeof(now)) != 0))
			publish(&now);
		if (telephony_call(&call) == 0 && bus &&
		    (!have_last_call || memcmp(&call, &last_call, sizeof(call)) != 0))
			publish_call(&call);
		usleep(POLL_US);
	}
	return NULL;
}

int telephony_status_start(void) {
	pthread_t tid;
	pthread_attr_t attr;

#ifdef FW89_TELEPHONY_MODEM
	/* The modem app's cell selection does not measure: the bars are the layer's level of
	 * the serving cell. */
	osmo_l23_set_serving_rxlev(l1_serving_rxlev);
#endif
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	int ret = -pthread_create(&tid, &attr, status_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(tid);
	return ret;
}
