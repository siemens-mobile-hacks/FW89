/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <fw89/bus.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_sms_send_flags { /* to combine */
	FW89_SMS_REQUEST_DELIVERY_REPORT =
	        0x01 /* one for each SMS; they arrive as messages of their own */
};

enum fw89_sms_state {
	FW89_SMS_RECEIVED,
	FW89_SMS_SENDING,
	FW89_SMS_SENT,
	FW89_SMS_FAILED,
	/* delivery reports, which are entries of their own: */
	FW89_SMS_REPORT_DELIVERED,
	FW89_SMS_REPORT_RETRYING,
	FW89_SMS_REPORT_UNDELIVERED,
	FW89_SMS_REPORT_OTHER
};
#define FW89_STRUCT_V_SMS 1
struct fw89_sms {
	uint32_t id;
	uint32_t unix_time; /* 0: unknown */
	int32_t error;      /* a negative errno, or the network's own code */
	uint8_t state;      /* enum fw89_sms_state */
	bool unread;
	bool sender_is_name; /* number holds a name, such as a company's */
	char number[FW89_PHONE_NUMBER_MAX + 1];
	char text[481]; /* UTF-8. Only the beginning of a longer one: fw89_sms_get_text() */
};

/* Room for the whole text of any message, with its end. */
#define FW89_SMS_TEXT_MAX 2048

#define FW89_STRUCT_V_SMS_LENGTH 1
struct fw89_sms_length {
	unsigned units_used;    /* used; a few signs count twice */
	unsigned unit_capacity; /* that fit into part_count messages */
	unsigned part_count;    /* how many SMS the text needs */
	bool gsm_alphabet;      /* false: a sign outside it, so each SMS holds only 70 */
};

/* Deletes by ID. Refresh visible indexes after success. An absent ID returns -ENOENT. */
int fw89_sms_delete(uint32_t id);

/* Looks up a nonzero mailbox ID from an SMS event or send result. Returns -ENOENT if removed.
 * Reading leaves the unread flag intact. */
int fw89_sms_get_by_id(uint32_t id, struct fw89_sms *out);

/* Reads a zero-based position, newest first. Returns -ENOENT at the end. Positions can change after
 * any mailbox event. Keep the returned ID. */
int fw89_sms_get_by_index(unsigned index, struct fw89_sms *out);

/* Copies the whole text of a stored message, of which struct fw89_sms has up to 480 bytes.
 * Returns 0, -ENOENT, or -ENOSPC when len is too small; FW89_SMS_TEXT_MAX always does. (SDK 1.2) */
int fw89_sms_get_text(uint32_t id, char *buf, size_t len);

/* Counts encoded units and required parts. Extension characters may consume two units. Returns
 * -E2BIG with counts still filled if the message exceeds the sending limit. */
int fw89_sms_get_length(const char *text, struct fw89_sms_length *out);

/* Clears unread for a stored ID. Repeating the request is harmless. An absent ID returns -ENOENT.
 */
int fw89_sms_mark_read(uint32_t id);

/* Queues only if the number of parts fits the confirmed maximum. 0 means queued, not delivered.
 * Track the ID via SMS events. Delivery reports have their own IDs. Never retry a queued send
 * automatically. */
int fw89_sms_submit_parts(
        const char *number, const char *text, unsigned max_parts, uint32_t flags, uint32_t *id);

/* Reads the cached count of unread stored messages, without returning their text. Refresh after
 * every SMS event, including ID 0. */
unsigned fw89_sms_unread_count(void);

#ifdef __cplusplus
}
#endif
