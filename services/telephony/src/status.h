/* SPDX-License-Identifier: MIT */
/* The registration thread (status.c): publishes telephony_status() on the bus when it changes.
 * radio_off: layer 1 refused and no stack runs; the status is "off" and every PIN and call
 * request is answered -ENETDOWN. Returns 0 or a negative errno. */
#include <stdbool.h>
#include <stdint.h>

#include <telephony/telephony.h>
int telephony_status_start(bool radio_off);
/* fw89 radio off|on: layer 1 stopped (the status "off", requests -ENETDOWN) or running again. */
void telephony_status_radio(bool on);
/* GSM turned off by the user: the status is TELEPHONY_RADIO_OFF while it stays off. */
void telephony_status_user_off(bool off);
/* TELEPHONY_REQ_RADIO (telephony.c): keeps the choice and switches layer 1. 0 or -errno. */
int telephony_radio_user(bool on);

/* From the L1CTL bridge: the card's answer to a VERIFY CHV (TELEPHONY_EVT_PIN). */
void telephony_pin_result(uint8_t result, uint8_t tries);
