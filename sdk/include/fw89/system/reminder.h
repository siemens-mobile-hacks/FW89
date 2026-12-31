/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/reminder.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Replaces the reminders of the Calendar app. One that shows stays; a snoozed
   one goes unless the list has its appointment, with the same text and time. The files are only
   written when something changed. 0, -EINVAL, or the error of the save, which leaves the old ones. */
int fw89_reminder_replace_all(const struct fw89_reminder *list, unsigned count);

#ifdef __cplusplus
}
#endif
