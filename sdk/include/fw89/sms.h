/* SPDX-License-Identifier: MIT */
/* One text SMS at a time. The newest record is at index 0. A send accepted locally
   is still pending until FW89_EV_SMS reports a change. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum fw89_sms_state {
	FW89_SMS_INBOX,
	FW89_SMS_SENDING,
	FW89_SMS_SENT, /* accepted by the SMS centre, recipient status arrives separately */
	FW89_SMS_FAILED,
	FW89_SMS_DELIVERED,
	FW89_SMS_REPORT_PENDING,
	FW89_SMS_REPORT_FAILED,
	FW89_SMS_REPORT_OTHER,
};

#define FW89_STRUCT_V_SMS 1
struct fw89_sms {
	uint32_t id;
	uint32_t time; /* Unix seconds, 0 if unavailable */
	int32_t error; /* negative errno or positive GSM RP cause */
	uint8_t state;
	bool unread;
	char number[33];
	char text[481]; /* UTF-8 */
};

/* 160 GSM septets or 70 UCS-2 characters. -E2BIG still gives both counts. */
int fw89_sms_length(const char *text, unsigned *used, unsigned *limit);
/* Up to 20 digits including an optional leading +. Returns the queued id on success.
   -EPERM if transmit is off, -ENETDOWN without service. */
/* Explicit multipart submission. Count first, confirm the number of SMS with
 * the user, then pass that count as max_parts. The original send accepts one. */
int fw89_sms_parts(const char *text);
int fw89_sms_submit(const char *number, const char *text, unsigned max_parts, uint32_t *id);
/* Request a separate SMS-STATUS-REPORT for each transmitted part.
 * Reports are independent mailbox items. The original send stays SENT. */
int fw89_sms_submit_report(const char *number, const char *text, unsigned max_parts,
        bool report, uint32_t *id);
int fw89_sms_send(const char *number, const char *text, uint32_t *id);
/* 1 for an alphanumeric address (even a name made of digits), 0 for a
 * numeric or legacy address, negative errno for a missing record or error. */
int fw89_sms_named(uint32_t id);
int fw89_sms_get(unsigned index, struct fw89_sms *out); /* -ENOENT after last */
int fw89_sms_read(uint32_t id); /* mark read */
int fw89_sms_delete(uint32_t id);
/* A message was refused since the phone started, because there was no room for it, and nothing
   was deleted since. The network keeps it and sends it again once there is room. FW89_EV_SMS with
   the id 0 tells of a change. (SDK 0.73) */
bool fw89_sms_held(void);

/* What waits in the network's mailboxes. */
enum fw89_sms_waiting {
	FW89_SMS_WAITING_VOICE,
	FW89_SMS_WAITING_FAX,
	FW89_SMS_WAITING_EMAIL,
	FW89_SMS_WAITING_OTHER,
	FW89_SMS_WAITING_KINDS,
};
/* Fills in how many per kind, 0xff for some. Returns how often the network has told since the
   phone started: 0 while it is what the SIM kept, or nothing is known. FW89_EV_SMS with the id 0
   tells of a change. (SDK 0.79) */
unsigned fw89_sms_waiting(uint8_t count[FW89_SMS_WAITING_KINDS]);
/* The last message that is only to be shown (class 0), which FW89 shows itself. It is in no list
   and gone after a restart; its id counts them from 1 on. -ENOENT without one. FW89_EV_SMS with
   the id 0 tells of a new one. (SDK 0.79) */
int fw89_sms_flash(struct fw89_sms *out);

/* Read one absolute EF-SMS record (1..254) without changing the card.
 * Poll until the result differs from -EAGAIN. Empty slots return -ENOENT.
 * A successful result has no phone mailbox id and is consumed once. */
int fw89_sms_sim_start(unsigned record, uint32_t *ticket);
int fw89_sms_sim_poll(uint32_t ticket, struct fw89_sms *out);

/* Read-only SIM snapshot. Start with a NULL reader and poll until next
 * returns a one-based record number, -ENOENT at end, or another error.
 * -EAGAIN means the scan is still in progress. Always close on exit. */
struct fw89_sms_reader;
int fw89_sms_sim_next(struct fw89_sms_reader **reader, struct fw89_sms *out);
void fw89_sms_sim_close(struct fw89_sms_reader *reader);

/* Copy a complete SMS.dat message into free EF-SMS slots after confirmation.
 * Poll for -EAGAIN, the first positive slot after all parts verify, or an
 * error. Some parts may remain on failure. Never auto-retry. */
int fw89_sms_sim_copy(uint32_t id, uint32_t *ticket);
int fw89_sms_sim_result(uint32_t ticket);

#define FW89_BROADCAST_TOPICS 8
#define FW89_STRUCT_V_BROADCAST 1
struct fw89_broadcast {
	uint16_t id, serial;
	uint8_t dcs, page, pages;
	char text[281]; /* At most 93 three-byte UTF-8 characters per page. */
};

/* Replace the session topic list. Zero topics disables reception. */
int fw89_broadcast_subscribe(const uint16_t *topics, unsigned count);
/* Return the topic count or -ENOSPC when the caller's array is too small. */
int fw89_broadcast_topics(uint16_t *topics, unsigned capacity);
/* Page numbers start at 1. -ENOENT until a complete message is available. */
int fw89_broadcast_read(unsigned page, struct fw89_broadcast *out);
