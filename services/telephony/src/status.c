/* SPDX-License-Identifier: MIT */
/*
 * The registration and the call as the UI shows them (telephony/telephony.h): layer23's state
 * (osmo_l23_status(), osmo_l23_call_status()) twice a second, published on the bus whenever it
 * changes; the PIN and call requests are answered as they come, in between.
 *
 * Normal dialling requires registration. Emergency setup also allows limited service.
 * Return -ENOTCONN before startup and -ENETUNREACH without a network. With layer 1 down (radio_off: it refused to start, or
 * fw89 radio off stopped it) the status is published as "off" and every request is answered
 * -ENETDOWN. With GSM turned off by the user (TELEPHONY_REQ_RADIO) the status is "gsm off"
 * (TELEPHONY_RADIO_OFF) instead, from the request on.
 * Nothing the UI asks waits for a stack that cannot answer.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <bus/bus.h>
#include <siegsm/l23/osmo_l23_call.h>
#include <siegsm/l23/osmo_l23_sim.h>
#include <siegsm/l23/osmo_l23_status.h>
#include <platform/board.h>
#include <siegsm/sim.h>
#include <telephony/telephony.h>

#include <siegsm/l1.h>
#include <siegsm/siegsm.h>
#include "diag.h"
#include "status.h"
#include "sms_internal.h"
#include "ussd_internal.h"

/* How often a card that failed is tried again while the stack runs without one. The stock tries
 * only at power-on (doc/hw/sim.md fact 9); a later try costs about 0.3 s without a card. */
#define SIM_RETRY_S 60
/* The first try comes sooner: a card that stopped answering during a read (doc/hw/sim.md, "Lost
 * answer bytes") usually answers again at once. */
#define SIM_RETRY_FIRST_S 5

static struct telephony_status last;
static bool have_last;
static struct telephony_call last_call;
static bool have_last_call;
static struct bus *bus;
static volatile bool radio_off;
static volatile bool user_off;
static int wake_fd[2] = {-1, -1};
static atomic_bool wake_pending;

void telephony_status_wake(void) {
	if (wake_fd[1] >= 0 && !atomic_exchange(&wake_pending, true))
		(void)!write(wake_fd[1], "", 1);
}

static void on_radio(void *ctx, bool on) {
	(void)ctx;
	radio_off = !on;
	telephony_status_wake();
}

void telephony_status_user_off(bool off) {
	user_off = off;
	telephony_status_wake();
}

int telephony_status(struct telephony_status *out) {
	struct l23_status l23;
	int ret;

	if (radio_off || user_off) {
		memset(out, 0, sizeof(*out));
		out->registration = user_off ? TELEPHONY_RADIO_OFF : TELEPHONY_OFF;
		return 0;
	}
	ret = osmo_l23_status(&l23);

	if (ret != 0)
		return ret;
	out->registration = l23.registration;
	out->signal = l23.signal;
	memcpy(out->operator, l23.operator, sizeof(out->operator));
	memcpy(out->msisdn, l23.msisdn, sizeof(out->msisdn));
	out->limit = TELEPHONY_LIMIT_NONE;
	if (out->registration == TELEPHONY_UNREGISTERED)
		out->limit = !telephony_transmit_on()             ? TELEPHONY_LIMIT_NO_TRANSMIT :
		             l23.update == L23_UPDATE_FAILED ? TELEPHONY_LIMIT_FAILED :
		                                               TELEPHONY_LIMIT_REGISTERING;
	return 0;
}

static void on_pin_result(void *ctx, enum siegsm_pin_result result, uint8_t tries) {
	(void)ctx;
	_Static_assert((int)SIEGSM_PIN_OK == TELEPHONY_PIN_OK &&
	               (int)SIEGSM_PIN_WRONG == TELEPHONY_PIN_WRONG &&
	               (int)SIEGSM_PIN_BLOCKED == TELEPHONY_PIN_BLOCKED, "PIN event codes");
	struct telephony_pin_result r = {result, tries};
	static const char *const names[] = {"ok", "wrong", "blocked"};

	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PIN, &r, sizeof(r));
	printf("telephony: pin %s (%u tries)\n", names[result], tries);
}

int telephony_status_init(void) {
	static const struct siegsm_config config = {
		.api_version = SIEGSM_API_VERSION,
		.radio = on_radio,
		.pin_result = on_pin_result,
	};

	return siegsm_init(&config);
}

const char *telephony_limit_name(uint8_t limit) {
	static const char *const names[] = {"", "registering", "limited service", "transmit off"};
	return limit < sizeof(names) / sizeof(names[0]) ? names[limit] : "?";
}

static void publish(const struct telephony_status *now) {
	static const char *const names[] = {"off", "searching", "unregistered", "registered",
	                                    "roaming", "pin required", "gsm off"};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_STATUS, now, sizeof(*now));
	last = *now;
	have_last = true;
	printf("telephony: %s %s signal %u%s%s%s%s%s\n", names[now->registration],
	       now->operator[0] ? now->operator : "-", now->signal, now->limit ? " (" : "",
	       telephony_limit_name(now->limit), now->limit ? ")" : "",
	       now->msisdn[0] ? " number " : "", now->msisdn);
}

/* The call, as the port's plain data. -ENOTCONN when no app runs. */
int telephony_call(struct telephony_call *out) {
	struct l23_call l23;
	int ret;

	if (radio_off)
		return -ENETDOWN;
	ret = osmo_l23_call_status(&l23);

	if (ret != 0)
		return ret;
	out->state = l23.state;
	out->dir = l23.dir;
	out->cause = l23.cause;
	memcpy(out->number, l23.number, sizeof(out->number));
	return 0;
}

bool telephony_call_active(void) {
	struct telephony_call call;

	return !user_off && telephony_call(&call) == 0 &&
	       (call.state == TELEPHONY_CALL_ACTIVE || call.state == TELEPHONY_CALL_WAITING ||
	        call.state == TELEPHONY_CALL_TWO || call.state == TELEPHONY_CALL_JOINING ||
	        call.state == TELEPHONY_CALL_CONFERENCE);
}

static void publish_call(const struct telephony_call *now) {
	static const char *const names[] = {"none", "dialing", "alerting", "incoming", "active",
	                                    "held", "ended", "waiting", "waiting-held", "two",
	                                    "joining", "conference"};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_CALL, now, sizeof(*now));
	if (now->state == TELEPHONY_CALL_ENDED)
		printf("telephony: call ended (cause %u) %s\n", now->cause, now->number);
	else if (now->state != TELEPHONY_CALL_NONE)
		printf("telephony: call %s %s %s\n", now->dir ? "incoming" : "outgoing",
		       names[now->state], now->number[0] ? now->number : "-");
	last_call = *now;
	have_last_call = true;
}

/* Enqueue only calls allowed under the current service state. */
static int dial(const char *number) {
	struct telephony_status now;

	if (radio_off || user_off)
		return -ENETDOWN;
	if (telephony_status(&now) != 0)
		return -ENOTCONN;
	if (now.registration == TELEPHONY_OFF) {
		struct sim_status card;
		sim_status(&card);
		if (card.starts && card.state == SIM_NO_ATR)
			return osmo_l23_call_dial_no_sim(number);
	}
	if (now.registration == TELEPHONY_UNREGISTERED)
		return osmo_l23_call_dial_limited(number);
	if (now.registration == TELEPHONY_REGISTERED || now.registration == TELEPHONY_ROAMING)
		return osmo_l23_call_dial(number);
	return -ENETUNREACH;
}

/* Why a dial was refused, in the console's words. */
static const char *dial_refusal(int err) {
	struct telephony_status now;

	if (radio_off)
		return "radio off";
	if (user_off)
		return "gsm off";
	if (err == -EINVAL)
		return "bad number";
	if (err == -EBUSY)
		return "busy";
	if (telephony_status(&now) != 0)
		return "no stack";
	switch (now.registration) {
	case TELEPHONY_UNREGISTERED:
		return now.limit == TELEPHONY_LIMIT_NO_TRANSMIT ? "not registered, transmit off" :
		       now.limit == TELEPHONY_LIMIT_FAILED      ? "not registered, limited service" :
		                                                  "not registered yet";
	case TELEPHONY_SEARCHING:
		return "no network";
	case TELEPHONY_PIN_REQUIRED:
		return "pin required";
	case TELEPHONY_OFF:
		return "no sim";
	default:
		return "refused by the stack";
	}
}

static void dial_refused(int err) {
	const char *why = dial_refusal(err);

	printf("telephony: dial refused %d (%s)\n", err, why);
	telephony_diag_event(DIAG_DIAL_REFUSED, "%d (%s)", err, why);
}

static void call_request(const struct bus_msg *req) {
	const struct telephony_call_req *c = (const struct telephony_call_req *)req->data;
	int ret;

	if (radio_off) {
		if (c->op == TELEPHONY_CALL_DIAL)
			dial_refused(-ENETDOWN);
		bus_reply(bus, req, -ENETDOWN, NULL, 0);
		return;
	}
	switch (c->op) {
	case TELEPHONY_CALL_DIAL:
		ret = dial(c->text);
		if (ret != 0)
			dial_refused(ret);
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
	case TELEPHONY_CALL_JOIN:
		ret = osmo_l23_call_join();
		break;
	case TELEPHONY_CALL_HOLD:
		ret = osmo_l23_call_hold();
		break;
	case TELEPHONY_CALL_RETRIEVE:
		ret = osmo_l23_call_retrieve();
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

	if (radio_off) {
		ret = -ENETDOWN;
	} else if (telephony_status(&now) != 0) {
		ret = -ENOTCONN;
	} else if (now.registration != TELEPHONY_PIN_REQUIRED) {
		ret = -EBUSY;
	} else {
		ret = n < sizeof(p->pin) ? osmo_l23_sim_pin(p->pin) : -EINVAL;
	}
	bus_reply(bus, req, ret, NULL, 0);
}

static void radio_request(const struct bus_msg *req, int len) {
	const struct telephony_radio_req *r = (const struct telephony_radio_req *)req->data;
	struct telephony_status now;
	int ret = len >= (int)sizeof(*r) ? telephony_radio_user(r->on != 0) : -EINVAL;

	bus_reply(bus, req, ret, NULL, 0);
	/* The new state at once, not at the next poll: the UI's menu reads it. */
	if (ret == 0 && telephony_status(&now) == 0 && (!have_last || memcmp(&now, &last, sizeof(now))))
		publish(&now);
}

static void transmit_request(const struct bus_msg *req, int len) {
	const struct telephony_transmit_req *r = (const struct telephony_transmit_req *)req->data;
	struct telephony_transmit out;
	int ret = telephony_transmit_request(len >= (int)sizeof(*r) ? r->op : 0xFF, &out);

	bus_reply(bus, req, ret, &out, sizeof(out));
}

static void request(const struct bus_msg *msg, int len) {
	if (msg->h.type == TELEPHONY_REQ_RADIO)
		radio_request(msg, len);
	else if (msg->h.type == TELEPHONY_REQ_TRANSMIT)
		transmit_request(msg, len);
	else if (msg->h.type == TELEPHONY_REQ_PIN)
		pin_request(msg);
	else if (msg->h.type == TELEPHONY_REQ_CALL)
		call_request(msg);
	else if (msg->h.kind == BUS_K_REQUEST || msg->h.kind == BUS_K_CALL)
		bus_reply(bus, msg, -ENOSYS, NULL, 0);
}

int telephony_sim_probe(void) {
	struct sim_atr atr;
	int ret = sim_start(&atr);

	if (ret == 0)
		osmo_l23_sim_insert();
	return ret;
}

/* The stack gave its card up (no answer, or it stopped answering): try it again now and then.
 * Returns the milliseconds to the next try, or -1 while there is nothing to try. */
static int sim_retry(const struct telephony_status *now) {
	static time_t last;
	static bool tried;
	struct sim_status s;
	struct timespec t;

	if (radio_off || now->registration != TELEPHONY_OFF || sim_up()) {
		last = 0;
		tried = false;
		return -1;
	}
	sim_status(&s);
	if (s.starts == 0)
		return -1;
	clock_gettime(CLOCK_MONOTONIC, &t);
	time_t every = tried ? SIM_RETRY_S : SIM_RETRY_FIRST_S;
	if (last != 0 && t.tv_sec - last < every)
		return (int)((last + every - t.tv_sec) * 1000 - t.tv_nsec / 1000000);
	if (last != 0) {
		telephony_sim_probe();
		tried = true;
	}
	last = t.tv_sec;
	return (tried ? SIM_RETRY_S : SIM_RETRY_FIRST_S) * 1000;
}

/* Compares the registration and the call with the last ones published whenever the stack's
 * loop has turned (osmo_l23_set_loop_hook(): a message from layer 1, a timer, a request) or
 * something else woke it (telephony_status_wake()), and answers requests as they come. */
static void *status_thread(void *arg) {
	(void)arg;
	bus = bus_open(BUS_EP_TELEPHONY, 4);
	telephony_sms_start();
	telephony_ussd_start();
	if (pipe(wake_fd) == 0) {
		fcntl(wake_fd[0], F_SETFL, O_NONBLOCK);
		fcntl(wake_fd[1], F_SETFL, O_NONBLOCK);
	}
	osmo_l23_set_loop_hook(telephony_status_wake);
	for (;;) {
		struct telephony_status now;
		struct telephony_call call;
		struct bus_msg msg;
		char drain[16];
		int wait = -1;

		/* Drained before the flag clears: a wake between the two is this turn's, and a byte
		   drained after it cleared would leave the flag set and every later wake unwritten. */
		while (wake_fd[0] >= 0 && read(wake_fd[0], drain, sizeof(drain)) > 0)
			;
		atomic_store(&wake_pending, false);
		telephony_dsp_poll();
		telephony_diag_poll();
		telephony_sms_publish(bus);
		telephony_ussd_publish(bus);
		if (telephony_status(&now) == 0) {
			if (bus && (!have_last || memcmp(&now, &last, sizeof(now)) != 0))
				publish(&now);
			wait = sim_retry(&now);
		}
		if (telephony_call(&call) == 0 && bus &&
		    (!have_last_call || memcmp(&call, &last_call, sizeof(call)) != 0))
			publish_call(&call);
		struct pollfd pfd[2] = {{.fd = bus ? bus_fd(bus) : -1, .events = POLLIN},
		                        {.fd = wake_fd[0], .events = POLLIN}};
		/* Without a pipe nothing wakes the thread: it looks every second instead. */
		if (wake_fd[0] < 0 && (wait < 0 || wait > 1000))
			wait = 1000;
		poll(pfd, 2, wait);
		int len;
		while (bus && (len = bus_recv(bus, &msg, 0)) != -EAGAIN)
			if (len >= 0)
				request(&msg, len);
	}
	return NULL;
}

int telephony_status_start(bool off) {
	pthread_t tid;
	pthread_attr_t attr;
	uint8_t records[4];

	osmo_l23_call_set_device_ecc(platform_board_ecc(records) ? records : NULL);

	radio_off = off;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	int ret = -pthread_create(&tid, &attr, status_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(tid);
	return ret;
}
