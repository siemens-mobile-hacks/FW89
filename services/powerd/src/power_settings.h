/* SPDX-License-Identifier: MIT */
/* powerd's settings namespace, shared by both powerds. */
#ifndef FW89_POWERD_POWER_SETTINGS_H
#define FW89_POWERD_POWER_SETTINGS_H

#include <settings/settings.h>

extern const struct settings_ns powerd_settings_ns;

/* Not the user's: what powerd learned of the battery and the deep sleep, for the next start, in a file of its own so that
   its saves never rewrite the settings. */
enum powerd_state {
	POWERD_STATE_GAUGE = 1, /* core.h, gauge_pack() */
	POWERD_STATE_CUTOFFS,   /* core.h, cutoff_pack() */
	POWERD_STATE_SLEEP,     /* sleep_hangs.h */
	POWERD_STATES = POWERD_STATE_SLEEP,
};
extern const struct settings_ns powerd_battery_ns;

/* The key of an enum powerd_setting, NULL for an unknown id. */
const struct settings_key *powerd_setting_key(int id);

#endif
