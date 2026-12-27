/* SPDX-License-Identifier: MIT */
/*
 * The vibrator's owner (doc/hw/vibra.md, "FW89 runtime"). powerd takes the requests; a thread of
 * its own switches the motor at the system tick's edges, so that neither powerd's work nor the
 * readings before a start make a pulse longer than asked.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* After powerd_thread() may be used. 0 or a positive errno. */
int vibration_start(void);
/* id and ms as in POWERD_REQ_VIBRATE; locked: a charger, a cable or the like is in, with which a
   MIDlet doesn't vibrate. Returns the motor's drive (0: none) or -errno. */
int vibration_request(unsigned sender, int id, int ms, bool available, bool locked);
void vibration_shutdown(void);

/* The thread's step at now_ms, a multiple of VIBRATION_STEP_MS: switches the motor if it is time
   and returns when to call again (UINT64_MAX: at the next request). For the thread and the test. */
#define VIBRATION_STEP_MS 10u /* the system tick */
uint64_t vibration_step(uint64_t now_ms);
