/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* Installed S66 only. Snapshot the original chip's audio data and battery
 * calibration before allowing other sectors of the same banks to be busy. */
bool sgold_route_snapshot(void);
bool sgold_resources_load(void);
bool sgold_resources_ready(void);
