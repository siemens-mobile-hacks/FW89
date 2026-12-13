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
int sms_book_get(unsigned slot, struct telephony_sms *msg);
int sms_book_insert(const struct telephony_sms *msg);
int sms_book_change(unsigned slot, bool remove, bool report, int result);
