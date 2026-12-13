/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TELEPHONY_USSD_TEXT 549

int telephony_ussd_send(const char *code, uint32_t *id);
int telephony_ussd_get(uint32_t id, int *status, bool *more, char text[TELEPHONY_USSD_TEXT]);
int telephony_ussd_reply(uint32_t id, const char *text);
int telephony_ussd_cancel(uint32_t id);
