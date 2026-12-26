/* SPDX-License-Identifier: MIT */
#pragma once

#include <bus/bus.h>

void telephony_sms_start(void);
/* telephony.c: the TP-MR used last, for a SIM that doesn't keep it, or -1. */
int telephony_sms_reference(void);
int telephony_sms_reference_keep(uint8_t last);
void telephony_sms_publish(struct bus *bus);
/* How long until it has something to tell by itself, in ms, or -1. */
int telephony_sms_wait(void);
/* A text that the SIM shows by itself, as a class 0 message. */
void telephony_sms_card_text(const char *text);
