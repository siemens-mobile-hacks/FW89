/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/bus.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Voice calls, with the same errors as fw89_sim_enter_pin() (-EINVAL for a bad number):
   fw89_call_start() starts one, answer() takes the incoming call, reject() refuses it,
   hangup() ends the one being dialled, alerting or active, call_clear() forgets an ended call
   once it was shown, dtmf() sends digits during a call. */
/* Only for a trusted Call action that already received user confirmation. */
void fw89_call_place_confirmed(const char *number);

int fw89_call_start(const char *number);

int fw89_call_answer(void);

int fw89_call_reject(void);

int fw89_call_hang_up(void);

int fw89_call_dismiss_ended(void);

int fw89_call_hold(void);

int fw89_call_resume(void);

/* Join the active and held calls after network confirmation. */
int fw89_call_join(void);

int fw89_call_send_tones(const char *digits);

#ifdef __cplusplus
}
#endif
