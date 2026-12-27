/* SPDX-License-Identifier: MIT */
/* When the DSP counts as hung and who hears of it (doc/dsp-manager.md "Hang recovery"), for both
 * families. The restart itself is the family's. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/dsp.h>

struct dsp_hang {
	bool armed; /* booted: from then on unanswered commands count */
	volatile bool hung;
	volatile unsigned int in_row; /* commands unanswered in a row */
	volatile unsigned int missed[DSP_PIPES]; /* replies on other pipes cannot clear these */
	volatile enum dsp_restart_reason reason;
	uint32_t hangs, restarts;
};
extern struct dsp_hang dsp_hang;

/* Any context, also the frame interrupt. The first one of a hang logs it and tells dsp_on_restart()'s
 * subscriber. */
void dsp_hang_mark(enum dsp_restart_reason why, unsigned int pipe, uint16_t id, const char *wait);
void dsp_hang_timeout(unsigned int pipe, uint16_t id, const char *wait);
void dsp_hang_answer(unsigned int pipe);
/* The DSP runs again: logs how long it took since start (hal_time_us()). */
void dsp_hang_over(uint64_t start);
void dsp_hang_notify(enum dsp_restart_event event, enum dsp_restart_reason why);

/* The family's line of what was running. */
void dsp_hang_log(void);
