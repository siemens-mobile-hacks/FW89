/* SPDX-License-Identifier: MIT */
/*
 * The registration and the call as the UI shows them (telephony/telephony.h): layer23's state
 * (osmo_l23_status(), osmo_l23_call_status()) after each stack wakeup,
 * published on the bus whenever it changes. PIN and call requests are answered as they arrive.
 *
 * Normal dialling requires registration. Emergency setup also allows limited service.
 * Return -ENOTCONN before startup and -ENETUNREACH without a network. With layer 1 down (radio_off: it refused to start, or
 * fw89 radio off stopped it) the status is published as "off" and every request is answered
 * -ENETDOWN. With GSM turned off by the user (TELEPHONY_REQ_RADIO) the status is "gsm off"
 * (TELEPHONY_RADIO_OFF) instead, from the request on. A call that was running then is published
 * as ended, and hanging it up and clearing it work without the stack.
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
#include <siegsm/l23/osmo_l23_fdn.h>
#include <siegsm/l23/osmo_l23_sim.h>
#include <siegsm/l23/osmo_l23_status.h>
#include <platform/board.h>
#include <siegsm/sim.h>
#include <telephony/telephony.h>

#include <siegsm/l1.h>
#include <siegsm/siegsm.h>
#include "diag.h"
#include "network.h"
#include "status.h"
#include "status_wake.h"
#include "sms_internal.h"
#include "toolkit.h"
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
static volatile bool stack_gone; /* the app's thread has ended: nothing there answers any more */
/* The last call when its radio or its stack went away: what the UI is told instead of it. */
static struct telephony_call cut;
static bool cut_shown;  /* cut is ENDED and not cleared yet */
static bool cut_held;   /* the stack still holds that call */
static int wake_fd[2] = {-1, -1};
static atomic_bool wake_pending;

void telephony_status_wake(void) {
	status_notify(wake_fd[1], &wake_pending);
}

static void on_radio(void *ctx, bool on) {
	(void)ctx;
	radio_off = !on;
	telephony_status_wake();
}

void telephony_status_stack_gone(void) {
	stack_gone = true;
	telephony_status_wake();
}

static bool down(void) {
	return radio_off || stack_gone;
}

bool telephony_status_up(void) {
	return !down() && !user_off;
}

void telephony_status_user_off(bool off) {
	user_off = off;
	telephony_status_wake();
}

/* What telephony_network_name() tells. */
struct names {
	char network[TELEPHONY_NETWORK_NAME], provider[TELEPHONY_NETWORK_NAME];
};
static pthread_mutex_t names_lock = PTHREAD_MUTEX_INITIALIZER;
static struct names names_now; /* under the lock */

static int status_read(struct telephony_status *out, struct names *whole) {
	_Static_assert(sizeof(whole->network) == L23_NAME_MAX, "names");
	struct l23_status l23;
	int ret;

	if (down() || user_off) {
		memset(out, 0, sizeof(*out));
		memset(whole, 0, sizeof(*whole));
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
	memcpy(whole->network, l23.name, sizeof(whole->network));
	memcpy(whole->provider, l23.provider, sizeof(whole->provider));
	out->limit = TELEPHONY_LIMIT_NONE;
	if (out->registration == TELEPHONY_UNREGISTERED)
		out->limit = !telephony_transmit_on()             ? TELEPHONY_LIMIT_NO_TRANSMIT :
		             l23.update == L23_UPDATE_FAILED ? TELEPHONY_LIMIT_FAILED :
		                                               TELEPHONY_LIMIT_REGISTERING;
	return 0;
}

int telephony_status(struct telephony_status *out) {
	struct names whole;

	return status_read(out, &whole);
}

int telephony_network_name(char name[TELEPHONY_NETWORK_NAME], char provider[TELEPHONY_NETWORK_NAME]) {
	pthread_mutex_lock(&names_lock);
	memcpy(name, names_now.network, sizeof(names_now.network));
	memcpy(provider, names_now.provider, sizeof(names_now.provider));
	pthread_mutex_unlock(&names_lock);
	return 0;
}

static bool names_changed(const struct names *whole) {
	pthread_mutex_lock(&names_lock);
	bool changed = strcmp(names_now.network, whole->network) || strcmp(names_now.provider, whole->provider);
	names_now = *whole;
	pthread_mutex_unlock(&names_lock);
	return changed;
}

/* The PUK's state for the UI, as far as the card told it. */
static void puk_asked(void) {
	int tries = l1_puk_tries();
	struct telephony_pin_result r = {tries == 0 ? TELEPHONY_PIN_BLOCKED : TELEPHONY_PIN_ASKED,
	                                 tries > 0 ? (uint8_t)tries : 0};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PUK, &r, sizeof(r));
	printf("telephony: puk asked (%d tries)\n", tries);
}

/* The PIN's tries before the user types it. */
static void pin_asked(int tries) {
	struct telephony_pin_result r = {TELEPHONY_PIN_ASKED, (uint8_t)tries};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PIN, &r, sizeof(r));
	printf("telephony: pin asked (%d tries)\n", tries);
}

static void on_pin_result(void *ctx, enum siegsm_pin_result result, uint8_t tries) {
	(void)ctx;
	_Static_assert((int)SIEGSM_PIN_OK == TELEPHONY_PIN_OK &&
	               (int)SIEGSM_PIN_WRONG == TELEPHONY_PIN_WRONG &&
	               (int)SIEGSM_PIN_BLOCKED == TELEPHONY_PIN_BLOCKED &&
	               (int)SIEGSM_PIN_ERROR == TELEPHONY_PIN_ERROR, "PIN event codes");
	struct telephony_pin_result r = {result, tries};
	static const char *const names[] = {"ok", "wrong", "blocked", "not judged"};

	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PIN, &r, sizeof(r));
	printf("telephony: pin %s (%u tries)\n", names[result], tries);
	if (bus && result == SIEGSM_PIN_BLOCKED)
		puk_asked();
}

static void on_puk_result(void *ctx, enum siegsm_pin_result result, uint8_t tries) {
	(void)ctx;
	struct telephony_pin_result r = {result, tries};
	static const char *const names[] = {"ok", "wrong", "blocked for good", "not judged"};

	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_PUK, &r, sizeof(r));
	printf("telephony: puk %s (%u tries)\n", names[result], tries);
	/* The answer was lost, but the card took the PUK: the PIN is asked for from here. */
	if (bus && result == SIEGSM_PIN_ERROR && l1_pin_tries() > 0)
		pin_asked(l1_pin_tries());
}

static void on_code_result(void *ctx, enum l23_sim_code code, enum siegsm_pin_result result,
        uint8_t tries) {
	(void)ctx;
	_Static_assert((int)L23_SIM_CHANGE_PIN == TELEPHONY_SIM_CHANGE_PIN &&
	                       (int)L23_SIM_CHANGE_PIN2 == TELEPHONY_SIM_CHANGE_PIN2 &&
	                       (int)L23_SIM_UNBLOCK_PIN2 == TELEPHONY_SIM_UNBLOCK_PIN2 &&
	                       (int)L23_SIM_PIN_ON == TELEPHONY_SIM_PIN_ON &&
	                       (int)L23_SIM_PIN_OFF == TELEPHONY_SIM_PIN_OFF &&
	                       (int)L23_SIM_FDN_ON == TELEPHONY_SIM_FDN_ON &&
	                       (int)L23_SIM_FDN_OFF == TELEPHONY_SIM_FDN_OFF &&
	                       (int)L23_SIM_FDN_WRITE == TELEPHONY_SIM_FDN_WRITE,
	               "SIM code ops");
	static const char *const names[] = {"pin change", "pin2 change", "pin2 unblock", "pin on", "pin off",
	        "fixed dialling on", "fixed dialling off", "fixed dialling list"};
	static const char *const results[] = {"ok", "wrong", "blocked", "not judged"};
	struct telephony_sim_code_result r = {code, result, tries};

	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_SIM_CODE, &r, sizeof(r));
	printf("telephony: %s %s (%u tries)\n", names[code], results[result], tries);
}

static void on_network_time(void *ctx, const struct siegsm_network_time *t) {
	(void)ctx;
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	struct telephony_time e = {.utc = t->utc, .zone_min = t->zone_min, .has_utc = t->has_utc,
	        .has_zone = t->has_zone, .mono_ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000};
	if (bus)
		bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_TIME, &e, sizeof(e));
	printf("telephony: network time %lld%s zone %d%s\n", (long long)t->utc, t->has_utc ? "" : " (none)",
	       t->zone_min, t->has_zone ? "" : " (none)");
}

int telephony_status_init(void) {
	static const struct siegsm_config config = {
		.api_version = SIEGSM_API_VERSION,
		.radio = on_radio,
		.pin_result = on_pin_result,
		.puk_result = on_puk_result,
		.network_time = on_network_time,
		.code_result = on_code_result,
		.toolkit = telephony_toolkit_due,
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

	/* Before the status, which opens the dialog. */
	if (now->registration == TELEPHONY_PIN_REQUIRED &&
	    (!have_last || last.registration != TELEPHONY_PIN_REQUIRED) && l1_pin_tries() >= 0) {
		int tries = l1_pin_tries();

		pin_asked(tries);
		if (tries == 0)
			puk_asked();
	}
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

	if (down())
		return -ENETDOWN;
	ret = osmo_l23_call_status(&l23);

	if (ret != 0)
		return ret;
	out->state = l23.state;
	out->dir = l23.dir;
	out->cause = l23.cause;
	out->inband = l23.inband;
	memcpy(out->number, l23.number, sizeof(out->number));
	return 0;
}

/* Not while the link is lost: there is no speech, and the sound path starts anew with the next
 * traffic channel. */
bool telephony_call_active(void) {
	struct telephony_call call;

	return !user_off && telephony_call(&call) == 0 &&
	       (call.state == TELEPHONY_CALL_ACTIVE || call.state == TELEPHONY_CALL_WAITING ||
	               ((call.state == TELEPHONY_CALL_ALERTING ||
	                        call.state == TELEPHONY_CALL_ALERTING_HELD) && call.inband) ||
	               call.state == TELEPHONY_CALL_TWO || call.state == TELEPHONY_CALL_JOINING ||
	               call.state == TELEPHONY_CALL_CONFERENCE);
}

static bool live(uint8_t state) {
	return state != TELEPHONY_CALL_NONE && state != TELEPHONY_CALL_ENDED;
}

bool telephony_call_live(void) {
	struct telephony_call call;

	return !user_off && telephony_call(&call) == 0 && live(call.state);
}

/* The call for the UI. One that lost its radio or its stack has ended, even if the stack cannot
 * say so or has not noticed: otherwise the call screen could never be left. */
static int call_view(struct telephony_call *out) {
	if (down()) {
		if (have_last_call && live(last_call.state)) {
			cut = last_call;
			cut.state = TELEPHONY_CALL_ENDED;
			cut.cause = 0;
			cut_shown = cut_held = true;
			if (!stack_gone)
				(void)(last_call.state == TELEPHONY_CALL_INCOMING ? osmo_l23_call_reject() :
				                                                    osmo_l23_call_hangup());
		}
		if (!cut_shown && !cut_held)
			return -ENETDOWN;
		*out = cut;
		return 0;
	}
	int ret = telephony_call(out);

	if (ret != 0 || (!cut_held && !cut_shown))
		return ret;
	if (cut_held && out->state != TELEPHONY_CALL_NONE) {
		if (out->state == TELEPHONY_CALL_ENDED)
			(void)osmo_l23_call_clear();
		*out = cut;
		return 0;
	}
	cut_held = false;
	if (out->state == TELEPHONY_CALL_NONE)
		*out = cut;
	else
		cut_shown = false;
	if (!cut_shown)
		memset(&cut, 0, sizeof(cut));
	return 0;
}

static void publish_call(const struct telephony_call *now) {
	static const char *const names[] = {"none", "dialing", "alerting", "incoming", "active",
	                                    "held", "ended", "waiting", "waiting-held", "two",
	                                    "joining", "conference", "lost"};

	bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_CALL, now, sizeof(*now));
	if (now->state == TELEPHONY_CALL_ENDED)
		printf("telephony: call ended (cause %u) %s\n", now->cause, now->number);
	else if (now->state == TELEPHONY_CALL_ACTIVE && now->cause)
		printf("telephony: call ending (cause %u) %s\n", now->cause, now->number);
	else if (now->state != TELEPHONY_CALL_NONE)
		printf("telephony: call %s %s %s\n", now->dir ? "incoming" : "outgoing",
		       names[now->state], now->number[0] ? now->number : "-");
	last_call = *now;
	have_last_call = true;
}

/* Enqueue only calls allowed under the current service state. */
static int dial(const char *number) {
	struct telephony_status now;

	if (telephony_sim_code_text(number))
		return -EINVAL;
	if (down() || user_off)
		return -ENETDOWN;
	if (telephony_status(&now) != 0)
		return -ENOTCONN;
	if (now.registration == TELEPHONY_REGISTERED || now.registration == TELEPHONY_ROAMING)
		return osmo_l23_call_dial(number);
	if (now.registration == TELEPHONY_PIN_REQUIRED)
		return -ENETUNREACH;

	int ret = osmo_l23_call_dial_limited(number);
	struct sim_status card;

	sim_status(&card);
	if (ret == -ENETUNREACH && card.starts && card.state != SIM_UP)
		ret = osmo_l23_call_dial_no_sim(number);
	return ret;
}

/* Why a dial was refused, in the console's words. */
static const char *dial_refusal(int err) {
	struct telephony_status now;

	if (down())
		return "radio off";
	if (user_off)
		return "gsm off";
	if (err == -EINVAL)
		return "bad number";
	if (err == -EBUSY)
		return "busy";
	if (err == -EACCES)
		return "fixed dialling";
	if (err == -EAGAIN)
		return "sim being read";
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
	bool over = cut_shown || cut_held;
	int ret;

	/* The call that was cut: the UI ends and clears it here. */
	if (over && c->op == TELEPHONY_CALL_CLEAR) {
		cut_shown = false;
		memset(&cut, 0, sizeof(cut));
		bus_reply(bus, req, 0, NULL, 0);
		return;
	}
	if (down()) {
		if (c->op == TELEPHONY_CALL_DIAL)
			dial_refused(-ENETDOWN);
		over = over || (have_last_call && live(last_call.state));
		ret = over && (c->op == TELEPHONY_CALL_HANGUP || c->op == TELEPHONY_CALL_REJECT) ? 0 :
		                                                                                 -ENETDOWN;
		bus_reply(bus, req, ret, NULL, 0);
		return;
	}
	switch (c->op) {
	case TELEPHONY_CALL_DIAL:
		ret = dial(c->text);
		if (ret != 0)
			dial_refused(ret);
		else
			cut_shown = cut_held = false; /* the stack is free again */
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

	if (down()) {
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

static void unblock_request(const struct bus_msg *req, int len) {
	const struct telephony_unblock *u = (const struct telephony_unblock *)req->data;
	struct telephony_status now;
	int ret;

	if (len < (int)sizeof(*u) || !memchr(u->puk, 0, sizeof(u->puk)) ||
	    !memchr(u->pin, 0, sizeof(u->pin)))
		ret = -EINVAL;
	else if (down())
		ret = -ENETDOWN;
	else if (telephony_status(&now) != 0)
		ret = -ENOTCONN;
	else if (now.registration != TELEPHONY_PIN_REQUIRED)
		ret = -EBUSY;
	else if (l1_pin_tries() > 0 || l1_puk_tries() == 0)
		ret = -EPERM;
	else
		ret = osmo_l23_sim_unblock(u->puk, u->pin);
	bus_reply(bus, req, ret, NULL, 0);
}

static struct telephony_sim_lock sim_lock(void) {
	return (struct telephony_sim_lock){.pin_on = (int8_t)l1_pin_on(),
	        .pin_tries = (int8_t)l1_pin_tries(), .puk_tries = (int8_t)l1_puk_tries(),
	        .pin2_tries = (int8_t)l1_pin2_tries(), .puk2_tries = (int8_t)l1_puk2_tries(),
	        .fdn = (int8_t)osmo_l23_fdn_state()};
}

/* The SIM's answer is known before it is asked. */
static bool code_refused(uint8_t op) {
	struct telephony_sim_lock l = sim_lock();

	switch (op) {
	case TELEPHONY_SIM_CHANGE_PIN:
	case TELEPHONY_SIM_PIN_OFF:
		return l.pin_on == 0 || l.pin_tries == 0;
	case TELEPHONY_SIM_PIN_ON:
		return l.pin_on == 1 || l.pin_tries == 0;
	case TELEPHONY_SIM_CHANGE_PIN2:
		return l.pin2_tries == 0;
	case TELEPHONY_SIM_UNBLOCK_PIN2:
		return l.puk2_tries == 0;
	default:
		return false;
	}
}

static int sim_ready(void) {
	struct telephony_status now;

	if (down())
		return -ENETDOWN;
	if (telephony_status(&now) != 0)
		return -ENOTCONN;
	return now.registration == TELEPHONY_OFF ? -ENODEV : 0;
}

/* A SIM that is read and asks for nothing. */
static int sim_idle(void) {
	struct telephony_status now;
	int ret = sim_ready();

	return ret == 0 && telephony_status(&now) == 0 && now.registration == TELEPHONY_PIN_REQUIRED ?
	               -EBUSY : ret;
}

static void sim_code_request(const struct bus_msg *req, int len) {
	const struct telephony_sim_code *c = (const struct telephony_sim_code *)req->data;
	int ret = sim_idle();

	if (len < (int)sizeof(*c) || !memchr(c->now, 0, sizeof(c->now)) ||
	    !memchr(c->next, 0, sizeof(c->next)))
		ret = -EINVAL;
	else if (ret == 0 && code_refused(c->op))
		ret = -EPERM;
	else if (ret == 0)
		ret = osmo_l23_sim_code(c->op, c->now, c->next[0] ? c->next : NULL);
	bus_reply(bus, req, ret, NULL, 0);
}

int telephony_fdn_count(void) {
	int ret = sim_idle();

	return ret ? ret : osmo_l23_fdn_count();
}

int telephony_fdn_get(unsigned place, char name[TELEPHONY_FDN_NAME], char number[TELEPHONY_FDN_NUMBER]) {
	_Static_assert(TELEPHONY_FDN_NAME == L23_FDN_NAME && TELEPHONY_FDN_NUMBER == L23_FDN_NUMBER, "sizes");
	struct l23_fdn_entry e;
	int ret = sim_idle();

	if (!ret)
		ret = osmo_l23_fdn_get(place, &e);
	if (ret)
		return ret;
	memcpy(name, e.name, sizeof(e.name));
	memcpy(number, e.number, sizeof(e.number));
	return e.cut;
}

static int pin2_ready(void) {
	int ret = sim_idle();

	return ret == 0 && l1_pin2_tries() == 0 ? -EPERM : ret;
}

int telephony_fdn_switch(bool on, const char *pin2) {
	int ret = pin2_ready();

	return ret ? ret : osmo_l23_fdn_switch(on, pin2);
}

int telephony_fdn_write(unsigned place, const char *name, const char *number, const char *pin2) {
	int ret = pin2_ready();

	return ret ? ret : osmo_l23_fdn_write(place, name, number, pin2);
}

static void sim_lock_request(const struct bus_msg *req) {
	struct telephony_sim_lock l = sim_lock();

	bus_reply(bus, req, sim_ready(), &l, sizeof(l));
}

static void radio_request(const struct bus_msg *req, int len) {
	const struct telephony_radio_req *r = (const struct telephony_radio_req *)req->data;
	struct telephony_status now;
	struct names whole;
	int ret = len >= (int)sizeof(*r) ? telephony_radio_user(r->on != 0) : -EINVAL;

	bus_reply(bus, req, ret, NULL, 0);
	/* The new state at once, not at the next poll: the UI's menu reads it. */
	if (ret == 0 && status_read(&now, &whole) == 0 &&
	    (names_changed(&whole) || !have_last || memcmp(&now, &last, sizeof(now))))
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
	else if (msg->h.type == TELEPHONY_REQ_UNBLOCK)
		unblock_request(msg, len);
	else if (msg->h.type == TELEPHONY_REQ_SIM_CODE)
		sim_code_request(msg, len);
	else if (msg->h.type == TELEPHONY_REQ_SIM_LOCK)
		sim_lock_request(msg);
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

	if (down() || now->registration != TELEPHONY_OFF || sim_up()) {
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
		struct names whole;
		struct telephony_call call;
		struct bus_msg msg;
		int wait = -1;

		status_drain(wake_fd[0], &wake_pending);
		int retry = telephony_dsp_poll();
		if (!stack_gone)
			telephony_diag_poll();
		telephony_sms_publish(bus);
		telephony_ussd_publish(bus);
		telephony_network_publish(bus);
		if (status_read(&now, &whole) == 0) {
			bool renamed = names_changed(&whole);
			if (bus && (renamed || !have_last || memcmp(&now, &last, sizeof(now)) != 0))
				publish(&now);
			wait = sim_retry(&now);
		}
		if (retry >= 0 && (wait < 0 || retry < wait))
			wait = retry;
		int poll_card = telephony_toolkit_poll();
		if (poll_card >= 0 && (wait < 0 || poll_card < wait))
			wait = poll_card;
		int card_clock = sim_clock_poll();
		if (card_clock >= 0 && (wait < 0 || card_clock < wait))
			wait = card_clock;
		int sms = telephony_sms_wait();
		if (sms >= 0 && (wait < 0 || sms < wait))
			wait = sms;
		if (call_view(&call) == 0 && bus &&
		    (!have_last_call || memcmp(&call, &last_call, sizeof(call)) != 0))
			publish_call(&call);
		struct pollfd pfd[2] = {{.fd = bus ? bus_fd(bus) : -1, .events = POLLIN},
		                        {.fd = wake_fd[0], .events = POLLIN}};
		/* Without a pipe nothing wakes the thread: it looks every second instead. */
		if (wake_fd[0] < 0 && (wait < 0 || wait > 1000))
			wait = 1000;
		poll(pfd, 2, wait);
		int len;
		for (int n = bus ? bus_pending(bus) : 0; n > 0 && (len = bus_recv(bus, &msg, 0)) != -EAGAIN;
		        n--)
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
