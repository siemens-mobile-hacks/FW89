/* SPDX-License-Identifier: MIT */
/*
 * When a PC's AT dialogue or OBEX session has the serial port to itself (doc/obex.md): the console
 * is muted from the first AT until ten quiet seconds after the last, and for as long as the link
 * isn't in AT mode; the phone stays awake for it, but not for an OBEX session that has been silent
 * for a minute (a closed page). Pure rules: obexd acts on them.
 */
#ifndef FW89_OBEXD_SESSION_H
#define FW89_OBEXD_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#include <obex/link.h>

/* After the last AT command the log stays muted this long: a PC tool's dialogue goes on. */
#define SESSION_AT_QUIET_MS 10000
/* Allow for a UART read ending at the first A without silencing a human typing a. */
#define SESSION_PREFIX_MS 100
#define SESSION_SILENT_MS 60000

struct session {
	bool muted;
	bool awake;       /* a PC has the port: stay awake and leave the line alone */
	bool prefix;      /* muted by a line's first A alone */
	bool input;       /* since the last session_cable() */
	bool cable_gone;
	uint32_t at_ms, input_ms;
};

/* The port delivered characters. */
void session_input(struct session *s, uint32_t now);
/* What obex_link_at_coming() sees in them, before the link does. */
void session_at(struct session *s, enum obex_at_preview at, uint32_t now);
/* The link took an AT command. */
void session_command(struct session *s, uint32_t now);
/* The console got a line of its own, or the port was taken away. */
void session_end(struct session *s);
/* Time passed; data: the link isn't in AT mode. The ms until the next call is due, or -1. */
int session_poll(struct session *s, bool data, uint32_t now);
/* One reading of the connector: true at the second in a row with no accessory and no input since
   the one before, since a character on the line can read as none. */
bool session_cable(struct session *s, bool none);

#endif
