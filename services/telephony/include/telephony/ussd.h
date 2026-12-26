/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TELEPHONY_USSD_TEXT 549

/* A session has this bit in its id when the network opened it: TELEPHONY_EVT_USSD tells of it. */
#define TELEPHONY_USSD_NETWORK 0x80000000u

int telephony_ussd_send(const char *code, uint32_t *id);
int telephony_ussd_get(uint32_t id, int *status, bool *more, char text[TELEPHONY_USSD_TEXT]);
/* Any text of the GSM alphabet up to 182 septets: -EILSEQ, -E2BIG. */
int telephony_ussd_reply(uint32_t id, const char *text);
int telephony_ussd_cancel(uint32_t id);
