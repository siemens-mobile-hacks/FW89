/* SPDX-License-Identifier: MIT */
#include "audiod/headset.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth/service.h>

struct link {
	char peer[18];
	unsigned session;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct link asked, played;

static void set(struct link *l, const char *peer, unsigned session) {
	snprintf(l->peer, sizeof(l->peer), "%s", session && peer ? peer : "");
	l->session = session;
}

void audiod_headset_asked(const char *address, unsigned session) {
	pthread_mutex_lock(&lock);
	set(&asked, address, session);
	pthread_mutex_unlock(&lock);
}

static bool returns(const struct bluetooth_status *s, const struct bluetooth_details *d) {
	/* A link that came back before the output noticed: the request is for a later session than the
	   one the output started in. */
	if (!asked.session || asked.session < played.session || strcmp(asked.peer, played.peer) ||
	        strcmp(s->peer, played.peer))
		return false;
	switch (s->link) {
		case BT_DISCONNECTING:
			return true;
		case BT_CONNECTING:
		case BT_PAIRING:
		case BT_CONFIGURING:
		case BT_CONNECTED:
			return d->session && d->session != asked.session && d->mode == BT_HEADPHONES;
		default:
			return false;
	}
}

bool audiod_headset_returns(bool started) {
	/* The output threads' stacks are small. */
	static struct bluetooth_status s;
	static struct bluetooth_details d;

	pthread_mutex_lock(&lock);
	bluetooth_status(&s);
	bluetooth_details(&d);
	if (started)
		set(&played, s.peer, d.session);
	bool ret = !started && returns(&s, &d);
	pthread_mutex_unlock(&lock);
	return ret;
}
