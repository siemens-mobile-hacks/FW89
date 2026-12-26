/* SPDX-License-Identifier: MIT */
/*
 * The routing script's selectors for what FW89 plays or records (doc/hw/audio-scripts.md facts 23,
 * 24, 62, 65, 66). Plain C, so that the host tests run every combination against the stock's scripts.
 */
#pragma once

#include <stdint.h>

#include <platform/audio_route.h>

#include "route_script.h"

/* Fills sel for user's request with this headset plugged in; *device is rs_request()'s. 0, or
 * -EINVAL for a combination no script has a route for. */
int route_select(enum audio_route_user user, const struct audio_route_config *c,
        enum audio_headset headset, uint8_t sel[RS_SELECTORS], int *device);

/* The Volume selector of a step, 1 (mute) to AUDIO_VOLUME_STEPS. */
uint8_t route_select_volume(unsigned int step);
