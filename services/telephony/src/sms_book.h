/* SPDX-License-Identifier: MIT */
#pragma once
#include "sms_dat.h"

#ifndef SMS_DIR
#define SMS_DIR "/data/sms"
#endif
#ifndef SMS_SYSTEM
#define SMS_SYSTEM "/data/System"
#endif
#define SMS_FOLDER SMS_SYSTEM "/SMS"
#define SMS_DAT_PATH SMS_FOLDER "/SMS.dat"

/* Caller holds the SMS service lock. The returned slot numbers are zero-based. */
int sms_book_init(uint32_t *ids, uint32_t *newest);
bool sms_book_named(unsigned slot);
int sms_book_get(unsigned slot, struct telephony_sms *msg);
int sms_book_submit(const struct telephony_sms *msg, const struct siegsm_sms_data *parts, unsigned n);
int sms_book_insert(const struct telephony_sms *msg);
/* ids is the live slot map for a multipart delivery, NULL for a single part. */
int sms_book_receive(const struct telephony_sms *msg, const uint8_t *record, uint32_t *ids);
int sms_book_change(unsigned slot, bool remove, bool report, int result);
