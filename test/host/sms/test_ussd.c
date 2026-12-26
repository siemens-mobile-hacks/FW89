/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <siegsm/l23/osmo_l23_ussd.h>
#include <telephony/ussd.h>
#include "ussd_internal.h"
#include "status.h"

static l23_ussd_result_fn response;
static bool tx, radio;
static int failure, events;
static uint32_t current;

void osmo_l23_ussd_callback(l23_ussd_result_fn fn) { response = fn; }
int osmo_l23_ussd_send(uint32_t id, const char *code) {
	assert(id && !strcmp(code, "*100#"));
	return failure;
}
int osmo_l23_ussd_reply(uint32_t id, const char *text) {
	assert(id == current && !strcmp(text, "1"));
	return failure;
}
int osmo_l23_ussd_cancel(uint32_t id) {
	assert(id == current);
	return failure;
}

bool telephony_transmit_on(void) { return tx; }
void telephony_diag_event(int kind, const char *fmt, ...) {
	(void)kind;
	(void)fmt;
}
bool telephony_radio_on(void) { return radio; }
int telephony_status(struct telephony_status *s) {
	s->registration = TELEPHONY_ROAMING;
	return 0;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	assert(b && topic == BUS_TOPIC_TELEPHONY && type == TELEPHONY_EVT_USSD);
	assert(len == sizeof(current) && !memcmp(data, &current, len));
	events++;
	return failure;
}

static void expect(int status, bool prompt, const char *text) {
	int rc;
	bool more;
	char result[TELEPHONY_USSD_TEXT];
	assert(!telephony_ussd_get(current, &rc, &more, result));
	assert(rc == status && more == prompt && !strcmp(result, text));
}

int main(void) {
	struct bus *bus = (struct bus *)&current;
	assert(telephony_ussd_send("300", &current) == -EINVAL);
	assert(telephony_ussd_send("*10a#", &current) == -EINVAL);
	assert(telephony_ussd_send("*100#", &current) == -EPERM);
	/* PINs, in any form. */
	assert(telephony_ussd_send("**04*1234*5678*5678#", &current) == -EINVAL);
	assert(telephony_ussd_send("**042*1234#", &current) == -EINVAL);
	assert(telephony_ussd_send("**05*12345678*5678*5678#", &current) == -EINVAL);
	assert(telephony_ussd_send("**052#", &current) == -EINVAL);
	tx = true;
	assert(telephony_ussd_send("*100#", &current) == -ENETDOWN);
	radio = true;
	assert(telephony_ussd_send("*100#", &current) == -EAGAIN);
	telephony_ussd_start();
	assert(!telephony_ussd_send("*100#", &current));
	assert(telephony_ussd_send("*100#", &current) == -EBUSY);
	expect(-EINPROGRESS, false, "");
	response(current, 0, "Выберите тариф", true);
	failure = -EAGAIN;
	telephony_ussd_publish(bus);
	assert(telephony_ussd_reply(current, "1") == -EAGAIN);
	expect(0, true, "Выберите тариф");
	failure = 0;
	telephony_ussd_publish(bus);
	telephony_ussd_publish(bus);
	assert(events == 2);
	assert(!telephony_ussd_reply(current, "1"));
	expect(-EINPROGRESS, false, "");
	assert(!telephony_ussd_cancel(current));
	assert(telephony_ussd_cancel(current) == -EALREADY);
	response(current, 0, "late prompt", true);
	expect(-EINPROGRESS, false, "");
	response(current, -ECANCELED, NULL, false);
	expect(-ECANCELED, false, "");
	uint32_t stale = current;
	assert(!telephony_ussd_send("*100#", &current));
	assert(current != stale && telephony_ussd_cancel(stale) == -ENOENT);
	response(stale, 0, "late", false);
	expect(-EINPROGRESS, false, "");
	response(current, 0, "Баланс", false);
	failure = -EAGAIN;
	assert(telephony_ussd_send("*100#", &current) == -EAGAIN);
	expect(0, false, "Баланс");
	failure = 0;
	assert(!telephony_ussd_send("*100#", &current));
	response(current, -ETIMEDOUT, NULL, false);
	expect(-ETIMEDOUT, false, "");

	/* The network opens sessions of its own: a text, and a question that is answered. */
	uint32_t own = current, count = (uint32_t)events;
	current = TELEPHONY_USSD_NETWORK | 1;
	response(current, 0, "News", false);
	telephony_ussd_publish(bus);
	assert(events == (int)count + 1);
	expect(0, false, "News");
	assert(telephony_ussd_reply(current, "1") == -ENOENT);
	current++;
	response(current, 0, "Go on?", true);
	expect(0, true, "Go on?");
	uint32_t other;
	assert(telephony_ussd_send("*100#", &other) == -EBUSY);
	assert(!telephony_ussd_reply(current, "1"));
	response(current, -ECONNABORTED, NULL, false);
	expect(-ECONNABORTED, false, "");
	assert(!telephony_ussd_send("*100#", &current) && current == own + 1);
	return 0;
}
