/* SPDX-License-Identifier: MIT */
#pragma once
#include "sms_dat.h"

#ifndef SMS_DIR
#include "platform/paths.h"
#define SMS_DIR FW89_VAR_SMS
#endif
#ifndef SMS_SYSTEM
#define SMS_SYSTEM "/data/System"
#endif
#define SMS_FOLDER SMS_SYSTEM "/SMS"
#define SMS_DAT_PATH SMS_FOLDER "/SMS.dat"

/* Caller holds the SMS service lock. The returned slot numbers are zero-based. */
int sms_book_init(uint32_t *ids, uint32_t *newest);
bool sms_book_named(unsigned slot);
bool sms_book_full(void);
/* The slot still holds the message it did when digest was taken with sms_book_digest(). */
uint32_t sms_book_digest(unsigned slot);
/* Returns the number of EF-SMS records in the allocated snapshot. */
int sms_book_export(unsigned slot, uint8_t **copy);
/* The slot starts a long message that is all here. */
bool sms_book_whole(unsigned slot);
/* The unread parts of long messages that aren't: those of one message have the same number, any
 * other slot 0. */
int sms_book_loose(uint8_t set[SMS_DAT_SLOTS]);
/* list holds slots + first, the newest message first. Brings the parts of a long message that
 * isn't joined together, in reading order, to the place of the newest of them. */
void sms_book_gather(uint8_t *list, unsigned n, unsigned first);
int sms_book_get(unsigned slot, struct telephony_sms *msg);
int sms_book_text(unsigned slot, char *text, size_t size);
int sms_book_submit(const struct telephony_sms *msg, const struct siegsm_sms_data *parts, unsigned n);
/* record holds the received SMS_DAT_RECORD bytes. ids is the live slot map for a multipart
 * delivery, NULL for a single part. */
int sms_book_receive(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids);
/* The same in the place of an older one with the same TP-PID and sender (TS 23.040 9.2.3.9), or
 * -ENOENT without one. Parts of one long message do not replace each other. */
int sms_book_replace(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids);
int sms_book_change(unsigned slot, bool remove, bool report, int result);

/* Card callers supply an independent array of zeroed links. */
struct sms_book_entry {
	uint32_t hash;
	uint32_t set; /* the same for all parts of a long message, or 0 */
	uint8_t part;
	uint8_t next; /* one-based slot, zero ends the message */
	bool free, named;
};

int sms_book_index_card(uint8_t records[][SMS_DAT_RECORD], unsigned count,
        struct sms_book_entry *links);
