/* SPDX-License-Identifier: MIT */
/* The registration thread (status.c): publishes telephony_status() on the bus when it changes.
 * radio_off: layer 1 refused and no stack runs; the status is "off" and every PIN and call
 * request is answered -ENETDOWN. Returns 0 or a negative errno. */
#include <stdbool.h>
#include <stdint.h>

#include <telephony/telephony.h>
/* SieGSM's events to the status (siegsm_init()): before layer 1 starts. */
int telephony_status_init(void);
int telephony_status_start(bool radio_off);
/* GSM turned off by the user: the status is TELEPHONY_RADIO_OFF while it stays off. */
void telephony_status_user_off(bool off);
/* TELEPHONY_REQ_RADIO (telephony.c): keeps the choice and switches layer 1. 0 or -errno. */
int telephony_radio_user(bool on);
/* The status thread's turn for a DSP restart (telephony.c): layer 1 restarts. */
void telephony_dsp_poll(void);
