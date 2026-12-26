/* SPDX-License-Identifier: MIT */
/* Layer 23 copies each command onto its queue. Replies arrive on the stack
 * thread and the status thread publishes just the ID, never the text. */
#include <errno.h>
#include <pthread.h>
#include <string.h>

#include <siegsm/l23/osmo_l23_ussd.h>
#include <telephony/ussd.h>

#include "diag.h"
#include "status.h"
#include "ussd_internal.h"

_Static_assert(TELEPHONY_USSD_TEXT == L23_USSD_TEXT, "USSD result size mismatch");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	uint32_t id;
	int status;
	bool more, changed, cancelling;
	char text[TELEPHONY_USSD_TEXT];
} session;
static uint32_t newest; /* of the phone's own sessions */
static bool ready;
_Static_assert(TELEPHONY_USSD_NETWORK == L23_USSD_NETWORK, "USSD origin");

static bool active(void) {
	return session.status == -EINPROGRESS || session.more;
}

static void pending(uint32_t id, bool cancelling) {
	session.id = id;
	session.status = -EINPROGRESS;
	session.more = session.changed = false;
	session.cancelling = cancelling;
	memset(session.text, 0, sizeof(session.text));
}

static void result(uint32_t id, int status, const char *text, bool more) {
	pthread_mutex_lock(&lock);
	/* The network opens a session only while there is no other. */
	if ((id & TELEPHONY_USSD_NETWORK) && session.id != id)
		pending(id, false);
	if (session.id == id && active() && !(more && session.cancelling)) {
		session.status = status;
		session.more = !status && more;
		session.changed = true;
		if (!text)
			text = "";
		size_t n = strnlen(text, sizeof(session.text));
		if (n == sizeof(session.text)) {
			session.status = -EOVERFLOW;
			session.more = false;
			n = 0;
		}
		memcpy(session.text, text, n);
		session.text[n] = 0;
	}
	pthread_mutex_unlock(&lock);
}

void telephony_ussd_start(void) {
	osmo_l23_ussd_callback(result);
	pthread_mutex_lock(&lock);
	ready = true;
	pthread_mutex_unlock(&lock);
}

void telephony_ussd_publish(struct bus *bus) {
	if (!bus)
		return;
	pthread_mutex_lock(&lock);
	if (session.changed &&
	    bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_USSD, &session.id, sizeof(session.id)) >= 0)
		session.changed = false;
	pthread_mutex_unlock(&lock);
}

int telephony_ussd_send(const char *code, uint32_t *id) {
	if (!code || !id)
		return -EINVAL;
	size_t len = strnlen(code, L23_USSD_CODE);
	if (len == L23_USSD_CODE)
		return -E2BIG;
	if (len < 2 || (*code != '*' && *code != '#') || code[len - 1] != '#' ||
	    strspn(code, "*#0123456789") != len || telephony_sim_code_text(code))
		return -EINVAL;
	if (!telephony_transmit_on()) {
		telephony_diag_event(DIAG_USSD_REFUSED, "-EPERM (transmit off)");
		return -EPERM;
	}
	struct telephony_status status;
	if (!telephony_radio_on() || telephony_status(&status) ||
	    (status.registration != TELEPHONY_REGISTERED && status.registration != TELEPHONY_ROAMING)) {
		telephony_diag_event(DIAG_USSD_REFUSED, "-ENETDOWN (%s)",
		                     telephony_radio_on() ? "not registered" : "radio off");
		return -ENETDOWN;
	}
	pthread_mutex_lock(&lock);
	uint32_t next = newest == TELEPHONY_USSD_NETWORK - 1 ? 1 : newest + 1;
	int rc = !ready ? -EAGAIN : active() ? -EBUSY : osmo_l23_ussd_send(next, code);
	if (!rc) {
		pending(next, false);
		*id = newest = next;
	}
	pthread_mutex_unlock(&lock);
	if (rc == -EACCES)
		telephony_diag_event(DIAG_USSD_REFUSED, "-EACCES (fixed dialling)");
	return rc;
}

int telephony_ussd_get(uint32_t id, int *status, bool *more, char text[TELEPHONY_USSD_TEXT]) {
	if (!status || !more || !text)
		return -EINVAL;
	pthread_mutex_lock(&lock);
	int rc = !id || id != session.id ? -ENOENT : 0;
	if (!rc) {
		*status = session.status;
		*more = session.more;
		memcpy(text, session.text, sizeof(session.text));
	}
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_ussd_reply(uint32_t id, const char *text) {
	if (!text || !*text)
		return -EINVAL;
	if (!telephony_transmit_on()) {
		telephony_diag_event(DIAG_USSD_REFUSED, "-EPERM (transmit off)");
		return -EPERM;
	}
	if (!telephony_radio_on())
		return -ENETDOWN;
	pthread_mutex_lock(&lock);
	int rc = !id || id != session.id || !session.more ? -ENOENT : osmo_l23_ussd_reply(id, text);
	if (!rc)
		pending(id, false);
	pthread_mutex_unlock(&lock);
	return rc;
}

int telephony_ussd_cancel(uint32_t id) {
	pthread_mutex_lock(&lock);
	int rc = !id || id != session.id || !active() ? -ENOENT :
	         session.cancelling ? -EALREADY : osmo_l23_ussd_cancel(id);
	if (!rc)
		pending(id, true);
	pthread_mutex_unlock(&lock);
	return rc;
}
