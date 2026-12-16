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

/* Copy one complete SMS.dat message into a free EF-SMS slot after user
 * confirmation. Poll for -EAGAIN, a positive verified slot or an error.
 * A failed verification leaves the outcome unknown. Never auto-retry. */
int fw89_sms_sim_copy(uint32_t id, uint32_t *ticket);
int fw89_sms_sim_result(uint32_t ticket);
