/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* TELEPHONY_EVT_SMS on BUS_TOPIC_TELEPHONY carries the changed uint32_t id.
 * Read the current list on open and on notifications. Newest first. The id 0 tells that
 * something beside the list changed: telephony_sms_held(), telephony_sms_waiting() or
 * telephony_sms_flash(). TELEPHONY_EVT_SMS_LOST: a message that came couldn't be saved, though the
 * mailbox isn't full. Told once, until another is saved. */
/* A message was refused for lack of room, and nothing was deleted since. */
bool telephony_sms_held(void);

/* What waits in the network's mailboxes. */
enum telephony_sms_waiting {
	TELEPHONY_SMS_WAITING_VOICE,
	TELEPHONY_SMS_WAITING_FAX,
	TELEPHONY_SMS_WAITING_EMAIL,
	TELEPHONY_SMS_WAITING_OTHER,
	TELEPHONY_SMS_WAITING_KINDS,
};
/* Fills in how many per kind, 0xff for some. Returns how often the network has told since the
 * start: 0 while it is the SIM's state from before, or nothing is known. */
unsigned telephony_sms_waiting(uint8_t count[TELEPHONY_SMS_WAITING_KINDS]);

enum telephony_sms_state {
	TELEPHONY_SMS_INBOX,
	TELEPHONY_SMS_SENDING,
	TELEPHONY_SMS_SENT, /* network service centre acknowledged, recipient status arrives separately */
	TELEPHONY_SMS_FAILED,
	TELEPHONY_SMS_DELIVERED,
	TELEPHONY_SMS_REPORT_PENDING,
	TELEPHONY_SMS_REPORT_FAILED,
	TELEPHONY_SMS_REPORT_OTHER,
};

struct telephony_sms {
	uint32_t id;
	uint32_t time; /* Unix seconds, 0 if unavailable */
	int32_t error; /* negative errno or positive GSM RP cause on failure */
	uint8_t state;
	bool unread;
	char number[33];
	char text[481]; /* UTF-8. A longer one is cut: telephony_sms_text() */
};

/* Room for the longest text in the mailbox, with its end: ten parts of 67 characters always fit. */
#define TELEPHONY_SMS_TEXT 2048u

/* One text SMS, no multipart. Returns 0 or -errno. Limit is 160 septets (including
 * extension escapes) or 70 UCS-2 characters. A valid but overlong string returns
 * -E2BIG and still sets both counts. */
int telephony_sms_length(const char *text, unsigned *used, unsigned *limit);
/* Queuing a send requires both user permission to transmit and registration.
 * The number is up to 20 digits including an optional leading + in the length.
 * On success *id identifies the pending message. */
/* Explicit multipart submission. Count first, confirm the number of SMS with
 * the user, then pass that count as max_parts. The original send accepts one. */
int telephony_sms_parts(const char *text);
int telephony_sms_submit(const char *number, const char *text, unsigned max_parts, uint32_t *id);
/* Request a separate SMS-STATUS-REPORT for each transmitted part.
 * Reports are independent mailbox items. The original send stays SENT. */
int telephony_sms_submit_report(const char *number, const char *text, unsigned max_parts,
        bool report, uint32_t *id);
int telephony_sms_send(const char *number, const char *text, uint32_t *id);
/* 1 for an alphanumeric address (even a name made of digits), 0 for a
 * numeric or legacy address, negative errno for a missing record or error. */
int telephony_sms_named(uint32_t id);
int telephony_sms_lookup(unsigned key, bool by_id, struct telephony_sms *out, bool *named);
unsigned telephony_sms_unread_count(void);
int telephony_sms_get(unsigned index, struct telephony_sms *out); /* -ENOENT at end */
/* The whole text. -ENOSPC if size is too small for it, -ESTALE if SMS.dat was changed outside. */
int telephony_sms_text(uint32_t id, char *text, size_t size);
int telephony_sms_read(uint32_t id); /* mark read */
/* The last class 0 message, which is in no list and gone after a restart. Its id counts them
 * from 1 on, apart from the others' ids. -ENOENT before the first. */
int telephony_sms_flash(struct telephony_sms *out);
int telephony_sms_delete(uint32_t id);

/* Read one absolute EF-SMS record (1..254) without changing the card.
 * Poll until the result differs from -EAGAIN. Empty slots return -ENOENT.
 * A successful result has no phone mailbox id and is consumed once. */
int telephony_sms_sim_start(unsigned record, uint32_t *ticket);
int telephony_sms_sim_poll(uint32_t ticket, struct telephony_sms *out);

/* Read-only SIM snapshot. Start with a NULL reader and poll until next
 * returns a one-based record number, -ENOENT at end, or another error.
 * -EAGAIN means the scan is still in progress. Always close on exit. */
struct telephony_sms_reader;
int telephony_sms_sim_next(struct telephony_sms_reader **reader, struct telephony_sms *out);
void telephony_sms_sim_close(struct telephony_sms_reader *reader);

/* Copy a complete SMS.dat message into free EF-SMS slots after confirmation.
 * Poll for -EAGAIN, the first positive slot after all parts verify, or an
 * error. Some parts may remain on failure. Never auto-retry. */
int telephony_sms_sim_copy(uint32_t id, uint32_t *ticket);
int telephony_sms_sim_result(uint32_t ticket);
