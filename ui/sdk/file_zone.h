/* SPDX-License-Identifier: MIT */
/* The time zone for the file systems (platform/rtc.h), whose threads ask while the UI may change
   it. */
#pragma once

#include "ui/zone.h"

/* At the start and when anything but the region's own summer time changes it. UI thread. */
void file_zone_set(const struct ui_zone *z);
