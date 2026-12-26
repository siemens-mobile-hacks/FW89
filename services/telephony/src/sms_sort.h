/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <telephony/sms.h>

/* What an incoming message is for, beside its text (doc/hw/stock-sms-ussd.md, "Sorting"). */
struct sms_sort {
	uint8_t kinds; /* bit per telephony_sms_waiting kind that the message tells about */
	uint8_t count[TELEPHONY_SMS_WAITING_KINDS]; /* 0 none, 0xff how many is not known */
	bool drop;    /* only the indication counts, the text is not kept */
	bool flash;   /* class 0: to be shown at once and kept nowhere */
	bool replace; /* takes the place of an older one of the same kind and sender */
};

/* tpdu is an SMS-DELIVER that sms_dat_deliver() took. */
void sms_sort(const uint8_t *tpdu, size_t len, struct sms_sort *out);
