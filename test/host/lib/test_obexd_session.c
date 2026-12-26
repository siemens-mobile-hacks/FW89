/* SPDX-License-Identifier: MIT */
/* services/obexd's session rules (session.h): when a PC's dialogue mutes the console, keeps the
 * phone awake and ends, on a clock moved by hand. */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "session.h"

static struct session s;

static void at_line(uint32_t now) {
	session_input(&s, now);
	session_at(&s, OBEX_AT_COMMAND, now);
	session_command(&s, now);
}

static void test_at(uint32_t t) {
	memset(&s, 0, sizeof(s));
	CHECK_INT(session_poll(&s, false, t), -1);
	CHECK(!s.muted && !s.awake);
	/* The first bytes already mute and keep awake, before the link answers. */
	session_input(&s, t);
	session_at(&s, OBEX_AT_COMMAND, t);
	CHECK(s.muted && s.awake);
	at_line(t + 9000);
	CHECK_INT(session_poll(&s, false, t + 9000), 10000);
	CHECK_INT(session_poll(&s, false, t + 18999), 1);
	CHECK(s.muted && s.awake);
	CHECK_INT(session_poll(&s, false, t + 19000), -1);
	CHECK(!s.muted && !s.awake);
}

static void test_prefix(void) {
	memset(&s, 0, sizeof(s));
	/* A typed "a" mutes for a moment only and doesn't take the port. */
	session_at(&s, OBEX_AT_PREFIX, 1000);
	CHECK(s.muted && !s.awake);
	CHECK_INT(session_poll(&s, false, 1040), 60);
	CHECK_INT(session_poll(&s, false, 1100), -1);
	CHECK(!s.muted);
	session_at(&s, OBEX_AT_PREFIX, 2000);
	session_at(&s, OBEX_AT_NONE, 2010);
	CHECK(!s.muted);
	session_at(&s, OBEX_AT_PREFIX, 3000);
	session_at(&s, OBEX_AT_COMMAND, 3010);
	CHECK(s.muted && s.awake);
	CHECK_INT(session_poll(&s, false, 3010), 10000);
	/* A second A inside the dialogue doesn't shorten it. */
	session_at(&s, OBEX_AT_PREFIX, 4000);
	CHECK_INT(session_poll(&s, false, 4000), 9010);
	/* Nor does OBEX data that is no line. */
	session_at(&s, OBEX_AT_NONE, 4000);
	CHECK(s.muted && s.awake);
	/* A console line ends it. */
	session_end(&s);
	CHECK(!s.muted && !s.awake);
}

static void test_data(void) {
	memset(&s, 0, sizeof(s));
	at_line(1000);
	/* Muted for as long as the session is open, awake until a minute after the last request. */
	CHECK_INT(session_poll(&s, true, 2000), 59000);
	session_input(&s, 40000);
	CHECK_INT(session_poll(&s, true, 40000), 60000);
	CHECK(s.muted && s.awake);
	CHECK_INT(session_poll(&s, true, 100000), -1);
	CHECK(s.muted && !s.awake);
	/* The page's next request takes the port again. */
	session_input(&s, 500000);
	CHECK_INT(session_poll(&s, true, 500000), 60000);
	CHECK(s.muted && s.awake);
	/* "+++": back in AT mode the dialogue ends as any other. */
	CHECK_INT(session_poll(&s, false, 503000), 7000);
	CHECK_INT(session_poll(&s, false, 510000), -1);
	CHECK(!s.muted && !s.awake);
}

static void test_cable(void) {
	memset(&s, 0, sizeof(s));
	CHECK(!session_cable(&s, false));
	CHECK(!session_cable(&s, true));
	CHECK(session_cable(&s, true));
	/* An upload: AC_RX low at a reading looks like no cable, but characters came. */
	for (int i = 0; i < 20; i++) {
		session_input(&s, (uint32_t)i * 500);
		CHECK(!session_cable(&s, true));
	}
	CHECK(!session_cable(&s, true));
	CHECK(!session_cable(&s, false));
	CHECK(!session_cable(&s, true));
	CHECK(session_cable(&s, true));
}

int main(void) {
	test_at(1000);
	test_at(UINT32_MAX - 5000); /* the clock wraps */
	test_prefix();
	test_data();
	test_cable();
	return check_result("test_obexd_session");
}
