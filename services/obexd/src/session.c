/* SPDX-License-Identifier: MIT */
#include "session.h"

void session_input(struct session *s, uint32_t now) {
	s->input = true;
	s->input_ms = now;
}

void session_command(struct session *s, uint32_t now) {
	s->muted = s->awake = true;
	s->prefix = false;
	s->at_ms = now;
}

void session_at(struct session *s, enum obex_at_preview at, uint32_t now) {
	if (at == OBEX_AT_COMMAND) {
		session_command(s, now);
	} else if (at == OBEX_AT_PREFIX && !s->muted) {
		s->muted = s->prefix = true;
		s->at_ms = now;
	} else if (at == OBEX_AT_NONE && s->prefix) {
		session_end(s);
	}
}

void session_end(struct session *s) {
	s->muted = s->awake = s->prefix = false;
}

/* The ms left of a span that began at since, 0 when it is over. */
static int left(uint32_t since, uint32_t span, uint32_t now) {
	return now - since < span ? (int)(span - (now - since)) : 0;
}

int session_poll(struct session *s, bool data, uint32_t now) {
	int ms;

	if (data) {
		s->muted = true;
		s->prefix = false;
		s->at_ms = now; /* the AT dialogue goes on after the session */
		ms = left(s->input_ms, SESSION_SILENT_MS, now);
		s->awake = ms > 0;
		return ms > 0 ? ms : -1;
	}
	if (!s->muted)
		return -1;
	ms = left(s->at_ms, s->prefix ? SESSION_PREFIX_MS : SESSION_AT_QUIET_MS, now);
	if (ms > 0)
		return ms;
	session_end(s);
	return -1;
}

bool session_cable(struct session *s, bool none) {
	bool gone = none && !s->input;

	s->input = false;
	if (!gone || !s->cable_gone) {
		s->cable_gone = gone;
		return false;
	}
	s->cable_gone = false;
	return true;
}
