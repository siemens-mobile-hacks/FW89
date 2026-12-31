/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/sms.h>

/* What waits in the network's mailboxes. */
enum fw89_sms_waiting_kind {
	FW89_SMS_WAITING_VOICE,
	FW89_SMS_WAITING_FAX,
	FW89_SMS_WAITING_EMAIL,
	FW89_SMS_WAITING_OTHER,
	FW89_SMS_WAITING_KINDS,
};

/* Read-only SIM snapshot. Start with a NULL reader and poll until next
 * returns a one-based record number, -ENOENT at end, or another error.
 * -EAGAIN means the scan is still in progress. Always close on exit. */
struct fw89_sms_reader;


#define FW89_BROADCAST_TOPICS 8
#define FW89_STRUCT_V_BROADCAST 1
struct fw89_broadcast {
	uint16_t id, serial;
	uint8_t dcs, page, pages;
	char text[281]; /* At most 93 three-byte UTF-8 characters per page. */
};




#ifdef __cplusplus
extern "C" {
#endif

/* A message was refused since the phone started, because there was no room for it, and nothing
   was deleted since. The network keeps it and sends it again once there is room. FW89_EV_SMS with
   the id 0 tells of a change. (SDK 0.73) */
bool fw89_sms_is_waiting_for_space(void);

/* Fills in how many per kind, 0xff for some. Returns how often the network has told since the
   phone started: 0 while it is what the SIM kept, or nothing is known. FW89_EV_SMS with the id 0
   tells of a change. (SDK 0.79) */
unsigned fw89_sms_get_mailbox_counts(uint8_t count[FW89_SMS_WAITING_KINDS]);

/* The last message that is only to be shown (class 0), which FW89 shows itself. It is in no list
   and gone after a restart; its id counts them from 1 on. -ENOENT without one. FW89_EV_SMS with
   the id 0 tells of a new one. (SDK 0.79) */
int fw89_sms_get_flash_message(struct fw89_sms *out);

int fw89_sms_sim_read_next(struct fw89_sms_reader **reader, struct fw89_sms *out);

void fw89_sms_sim_close_reader(struct fw89_sms_reader *reader);

/* Copy a complete SMS.dat message into free EF-SMS slots after confirmation.
 * Poll for -EAGAIN, the first positive slot after all parts verify, or an
 * error. Some parts may remain on failure. Never auto-retry. */
int fw89_sms_sim_start_copy(uint32_t id, uint32_t *ticket);

int fw89_sms_sim_copy_result(uint32_t ticket);

/* Replace the session topic list. Zero topics disables reception. */
int fw89_cell_broadcast_set_topics(const uint16_t *topics, unsigned count);

/* Return the topic count or -ENOSPC when the caller's array is too small. */
int fw89_cell_broadcast_get_topics(uint16_t *topics, unsigned capacity);

/* Page numbers start at 1. -ENOENT until a complete message is available. */
int fw89_cell_broadcast_get_page(unsigned page, struct fw89_broadcast *out);

#ifdef __cplusplus
}
#endif
