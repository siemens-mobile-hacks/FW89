/* SPDX-License-Identifier: MIT */
/* The stock's vibration patterns, taken from the user's fullflash at build time
   (tools/re/vibra_patterns.py). */
#include "vibration.h"

#include <fw89_vibra_patterns.h>

const struct vibra_pattern *const vibration_patterns = vibra_patterns;
