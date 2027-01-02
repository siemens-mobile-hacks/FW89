/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/settings.h>

#ifdef __cplusplus
extern "C" {
#endif

int fw89_system_setting_set(enum fw89_system_setting id, int32_t value);

/* Every phone setting above back to its default ("Reset settings"). Files, the library, app
   settings, the time and the time zone stay. 0, or the first error (the other settings are still
   reset). */
int fw89_system_setting_reset_all(void);

/* SGOLD: the phone started at 104 MHz because its full memory couldn't keep the mark that guards a
   start at 208 MHz, and no speed has been chosen since. */
bool fw89_system_speed_held(void);

#ifdef __cplusplus
}
#endif
