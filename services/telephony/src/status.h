/* SPDX-License-Identifier: MIT */
/* The registration thread (status.c): publishes telephony_status() on the bus when it changes.
 * Returns 0 or a negative errno. */
#include <stdint.h>

#include <telephony/telephony.h>
int telephony_status_start(void);

/* From the L1CTL bridge: the card's answer to a VERIFY CHV (TELEPHONY_EVT_PIN). */
void telephony_pin_result(uint8_t result, uint8_t tries);
