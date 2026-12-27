/* SPDX-License-Identifier: MIT */
/*
 * The vibrator's owner (doc/hw/vibra.md, "FW89 runtime"). powerd takes the requests; a thread of
 * its own switches the motor at the system tick's edges, so that neither powerd's work nor the
 * readings before a start make a pulse longer than asked.
 *
 * Every request passes one limit, taken from the stock ("The limit"): the stock's own patterns
 * play as on the stock, a MIDlet gets the stock's beat for MIDlets, and everything else is cut
 * into the pulses and pauses of the stock's plainest effect. After each run of the motor comes a
 * pause that no later request, whoever sends it, can shorten; one that ends or replaces a rhythm
 * waits until the motor has rested as that rhythm would have let it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* A pattern: levels and how long each lasts, repeated from the start. */
struct vibra_step {
	uint8_t ticks;    /* of the stock's 60/13 ms */
	uint8_t strength; /* 0..100 */
};
struct vibra_pattern {
	uint8_t number, n;
	const struct vibra_step *steps;
};
/* The stock's, up to number 0 (gen/fw89_vibra_patterns.h; a test brings its own). */
extern const struct vibra_pattern *const vibration_patterns;

/* After powerd_thread() may be used. 0 or a positive errno. */
int vibration_start(const char *phone);
/* id and ms as in POWERD_REQ_VIBRATE; locked: a charger, a cable or the like is in, with which
   neither a pattern nor a MIDlet nor a ringtone's note vibrates. Returns the motor's drive
   (0: none) or -errno. */
int vibration_request(unsigned sender, int id, int ms, bool available, bool locked);
void vibration_shutdown(void);
/* The patterns this phone offers, bit N for number N, and the one its stock rings with. */
uint32_t vibration_offered(const char *phone, int *ring);

/* The thread's step at now_ms, a multiple of VIBRATION_STEP_MS: switches the motor if it is time
   and returns when to call again (UINT64_MAX: at the next request). For the thread and the test. */
#define VIBRATION_STEP_MS 10u /* the system tick */
uint64_t vibration_step(uint64_t now_ms);
/* The same for the guard, a second thread that switches off a motor the first one left running. */
uint64_t vibration_guard(uint64_t now_ms);
