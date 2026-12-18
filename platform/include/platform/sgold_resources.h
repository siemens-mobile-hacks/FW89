/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* The S66's DSP startup stream and route tables are the image's own copies (tools/sgold/audio.py,
 * D111); false when the build had no donor fullflash, and then the DSP stays off. */
bool sgold_route_valid(void);
bool sgold_audio_ready(void);
/* Installed S66 only: snapshots the EELITE battery calibration before storage may make the bank
 * busy. False if it is missing or invalid. */
bool sgold_calibration_load(void);
bool sgold_calibration_ready(void);
