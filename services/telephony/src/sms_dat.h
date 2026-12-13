/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>
#include <telephony/sms.h>

#define SMS_DAT_SLOTS 100u
#define SMS_DAT_RECORD 178u

struct sms_dat {
	uint8_t reserved[2];
	uint8_t slots[SMS_DAT_SLOTS][SMS_DAT_RECORD];
};

struct sms_parts {
	uint16_t ref;
	uint8_t total, part;
};

int sms_dat_decode(const uint8_t *slot, struct telephony_sms *out, struct sms_parts *parts);
int sms_dat_encode(uint8_t *slot, const struct telephony_sms *msg);
bool sms_dat_empty(const uint8_t *slot);
void sms_dat_clear(uint8_t *slot);
