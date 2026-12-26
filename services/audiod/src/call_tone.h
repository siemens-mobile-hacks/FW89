/* SPDX-License-Identifier: MIT */
/*
 * The tones of a call that the phone makes itself (doc/hw/srt.md, "Call tones"): the other phone
 * ringing, a second caller, and why a call ended. Plain C, so that the host tests run every cause.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <telephony/telephony.h>

enum call_tone {
	CALL_TONE_NONE,
	CALL_TONE_RINGING, /* the other phone rings; until something changes */
	CALL_TONE_WAITING, /* a second caller; the same */
	CALL_TONE_BUSY,
	CALL_TONE_CONGESTION,
	CALL_TONE_DROPPED, /* the radio link of a connected call was lost */
	CALL_TONE_FAILED,
	CALL_TONE_ALARM, /* an alarm or a reminder came due in the call */
	CALL_TONES,
};

struct call_tone_def {
	const char *name;
	const uint16_t *words; /* an SRT stream (lib/srt) */
	uint8_t n;
	uint8_t level; /* 1 to 5, as a call's volume: where no call is connected */
	bool endless;
};

/* The tone for a call that went from *from to *to. */
enum call_tone call_tone_for(const struct telephony_call *from, const struct telephony_call *to);
const struct call_tone_def *call_tone_def(enum call_tone tone);
