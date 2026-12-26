/* SPDX-License-Identifier: MIT */
#include <srt/srt.h>

#include "call_tone.h"

#define PAUSE(ms) SRT_NOTHING, ms
#define MARK      SRT_MARKER, 0
#define TIMES(n)  SRT_REPEAT_END, n
#define FOREVER   SRT_LOOP, 0

static const uint16_t ringing[] = {MARK, 425, 1000, PAUSE(4000), FOREVER};
static const uint16_t waiting[] = {MARK, 425, 200, PAUSE(600), 425, 200, PAUSE(3000), FOREVER};
static const uint16_t busy[] = {MARK, 425, 500, PAUSE(500), TIMES(5)};
static const uint16_t congestion[] = {MARK, 425, 200, PAUSE(200), TIMES(5)};
static const uint16_t dropped[] = {MARK, 425, 200, PAUSE(200), TIMES(3)};
static const uint16_t failed[] = {MARK, 950, 330, 1400, 330, 1800, 330, PAUSE(1000), TIMES(3)};
static const uint16_t alarm[] = {860, 210};

#define DEF(stream, lvl, loop) \
	{.name = #stream, .words = stream, .n = sizeof(stream) / 2, .level = lvl, .endless = loop}

static const struct call_tone_def defs[CALL_TONES] = {
        [CALL_TONE_RINGING] = DEF(ringing, 4, true),
        [CALL_TONE_WAITING] = DEF(waiting, 4, true),
        [CALL_TONE_BUSY] = DEF(busy, 2, false),
        [CALL_TONE_CONGESTION] = DEF(congestion, 4, false),
        [CALL_TONE_DROPPED] = DEF(dropped, 4, false),
        [CALL_TONE_FAILED] = DEF(failed, 2, false),
        [CALL_TONE_ALARM] = DEF(alarm, 4, false),
};

const struct call_tone_def *call_tone_def(enum call_tone tone) {
	return &defs[tone];
}

static enum call_tone ended(bool connected, uint8_t cause) {
	switch (cause) {
		case 0:  /* this phone hung up, or its radio went off */
		case 16: /* the other did */
		case 22:
		case 30:
		case 31:
			return CALL_TONE_NONE;
		case 17:
			return CALL_TONE_BUSY;
		case 41:
			if (connected)
				return CALL_TONE_DROPPED; /* also what the mobile stack says of a lost link */
			return CALL_TONE_CONGESTION;
		case 34:
		case 42:
		case 44:
		case 49:
		case 58:
			return CALL_TONE_CONGESTION;
		case 47: /* the stack's other word for it */
			return connected ? CALL_TONE_DROPPED : CALL_TONE_FAILED;
		default:
			return CALL_TONE_FAILED;
	}
}

enum call_tone call_tone_for(const struct telephony_call *from, const struct telephony_call *to) {
	switch (to->state) {
		case TELEPHONY_CALL_ALERTING:
		case TELEPHONY_CALL_ALERTING_HELD:
			return to->inband ? CALL_TONE_NONE : CALL_TONE_RINGING;
		case TELEPHONY_CALL_WAITING:
		case TELEPHONY_CALL_WAITING_HELD:
			return CALL_TONE_WAITING;
		case TELEPHONY_CALL_HELD:
			return from->state == TELEPHONY_CALL_DIALING_HELD || from->state == TELEPHONY_CALL_ALERTING_HELD
			               ? ended(false, to->cause)
			               : CALL_TONE_NONE;
		case TELEPHONY_CALL_ENDED:
			/* A call that nobody answered here just stops ringing. One ACTIVE with a cause had
			 * the network's announcement. */
			if (from->state == TELEPHONY_CALL_NONE || from->state == TELEPHONY_CALL_ENDED ||
			        from->state == TELEPHONY_CALL_INCOMING ||
			        (from->state == TELEPHONY_CALL_ACTIVE && from->cause))
				return CALL_TONE_NONE;
			return ended(from->state >= TELEPHONY_CALL_ACTIVE, to->cause);
		default:
			return CALL_TONE_NONE;
	}
}
