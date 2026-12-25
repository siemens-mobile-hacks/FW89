/* SPDX-License-Identifier: MIT */
/* services/audiod/src/headset.c: when the headset that went away comes back as the user asked,
 * with the states the Bluetooth service shows in each case. */
#include <audiod/headset.h>

#include <stdio.h>
#include <string.h>

#include <bluetooth/service.h>

#define A "00:11:22:33:44:55"
#define B "66:77:88:99:AA:BB"

static struct bluetooth_status now;
static struct bluetooth_details details;
static int failures;

#define CHECK(c)                                                    \
	do {                                                            \
		if (!(c)) {                                                 \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                             \
		}                                                           \
	} while (0)

void bluetooth_status(struct bluetooth_status *out) {
	*out = now;
}

void bluetooth_details(struct bluetooth_details *out) {
	*out = details;
}

static bool in(enum bt_link link, const char *peer, unsigned mode, unsigned session) {
	now.link = link;
	snprintf(now.peer, sizeof(now.peer), "%s", peer);
	details.mode = mode;
	details.session = session;
	return audiod_headset_returns(false);
}

static void plays(const char *peer, unsigned session) {
	in(BT_CONNECTED, peer, BT_HEADPHONES, session);
	CHECK(!audiod_headset_returns(true));
}

int main(void) {
	/* Another codec: the service goes from the old link to the new one. */
	plays(A, 5);
	CHECK(!in(BT_CONFIGURING, A, BT_HEADPHONES, 5));
	audiod_headset_asked(A, 5);
	CHECK(in(BT_DISCONNECTING, A, BT_HEADPHONES, 5));
	CHECK(in(BT_CONNECTING, A, BT_HEADPHONES, 6));
	CHECK(in(BT_CONFIGURING, A, BT_HEADPHONES, 6));
	CHECK(in(BT_CONNECTED, A, BT_HEADPHONES, 6));
	CHECK(!in(BT_LINK_ERROR, A, BT_HEADPHONES, 0));
	CHECK(!in(BT_DISCONNECTED, "", 0, 0));

	/* It plays again; from now on that request is over. */
	plays(A, 6);
	CHECK(!in(BT_DISCONNECTING, A, BT_HEADPHONES, 6));
	CHECK(!in(BT_CONNECTING, A, BT_HEADPHONES, 7));

	/* Out of range, and back in place of its own old link: nobody asked. */
	CHECK(!in(BT_CONNECTED, A, BT_HEADPHONES, 7));

	/* The link comes back so soon that the output goes on in the new session unnoticed. The next
	   request names that session. */
	audiod_headset_asked(A, 6);
	audiod_headset_asked(A, 7);
	CHECK(!in(BT_CONNECTED, A, BT_HEADPHONES, 7));
	CHECK(in(BT_DISCONNECTING, A, BT_HEADPHONES, 7));
	CHECK(in(BT_CONNECTING, A, BT_HEADPHONES, 8));
	plays(A, 8);
	CHECK(!in(BT_DISCONNECTING, A, BT_HEADPHONES, 8));
	plays(A, 6);

	/* Another service, or another headset. */
	audiod_headset_asked(A, 0);
	CHECK(!in(BT_DISCONNECTING, A, BT_HEADPHONES, 6));
	audiod_headset_asked(B, 6);
	CHECK(!in(BT_DISCONNECTING, A, BT_HEADPHONES, 6));
	CHECK(!in(BT_CONNECTING, B, BT_HEADPHONES, 7));
	audiod_headset_asked(A, 6);
	CHECK(!in(BT_CONNECTING, B, BT_HEADPHONES, 7));
	CHECK(!in(BT_CONNECTING, A, BT_BROWSE, 7));

	/* The user ends the link while it is on its way. */
	CHECK(in(BT_CONNECTING, A, BT_HEADPHONES, 7));
	audiod_headset_asked(NULL, 0);
	CHECK(!in(BT_DISCONNECTING, A, BT_HEADPHONES, 7));
	return failures ? 1 : 0;
}
