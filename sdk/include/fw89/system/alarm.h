/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/alarm.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One system countdown, independent of application lifetime. Duration and return value
   are seconds. Set a nonzero duration to reset, or pass zero for the other commands. */
enum fw89_countdown_command {
	FW89_COUNTDOWN_READ,
	FW89_COUNTDOWN_START,
	FW89_COUNTDOWN_PAUSE
};

unsigned fw89_countdown(unsigned seconds, int command, unsigned *duration, bool *running);

#ifdef __cplusplus
}
#endif
