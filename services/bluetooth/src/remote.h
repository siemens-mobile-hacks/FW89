/* SPDX-License-Identifier: MIT */
/* AVRCP while the phone is a speaker: an amplifier (target of category 2) whose volume the sender
 * and the phone's keys share. Only the controller worker calls these. */
#pragma once

#include "avrcp.h"

int remote_command(const uint8_t *p, size_t n, uint8_t out[AVRCP_REPLY]);
/* What the phone has to say to the sender, up to AVRCP_REPLY bytes. */
int remote_poll(uint8_t *out);
/* The time in ms until remote_poll() may have something without a kick, or UINT_MAX. */
unsigned remote_wait(void);
void remote_closed(void);
