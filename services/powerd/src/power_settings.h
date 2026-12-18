/* SPDX-License-Identifier: MIT */
/* powerd's settings namespace, shared by both powerds. */
#ifndef FW89_POWERD_POWER_SETTINGS_H
#define FW89_POWERD_POWER_SETTINGS_H

#include <settings/settings.h>

extern const struct settings_ns powerd_settings_ns;

/* The key of an enum powerd_setting, NULL for an unknown id. */
const struct settings_key *powerd_setting_key(int id);

#endif
