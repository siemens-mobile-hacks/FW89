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
/* Something the status thread compares changed outside the stack's loop (a DSP restart, the
   radio switched): it looks again now. Never blocks; safe from any thread. */
void telephony_status_wake(void);
/* GSM turned off by the user: the status is TELEPHONY_RADIO_OFF while it stays off. */
void telephony_status_user_off(bool off);
/* TELEPHONY_REQ_RADIO (telephony.c): keeps the choice and switches layer 1. 0 or -errno. */
int telephony_radio_user(bool on);
/* The stack's thread has ended and will not answer: "off" from here on. */
void telephony_status_stack_gone(void);
/* The status thread's turn for a DSP restart (telephony.c): layer 1 restarts. The milliseconds
 * to the next try when it did not come up, else -1. */
int telephony_dsp_poll(void);
/* An event after which the service logs its state line and report by itself (telephony.c; kinds
 * in diag.h), rate-limited per kind. detail: printf's, the event's own words. Cheap for the
 * caller: the report thread prints it. */
void telephony_diag_event(int kind, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* The status thread's poll: the stack's state compared with the last one, for the events that
 * come from it (a failed update or attach, a lost camp, no cell). */
void telephony_diag_poll(void);
/* The words of enum telephony_limit for the console: "" for none. */
const char *telephony_limit_name(uint8_t limit);
