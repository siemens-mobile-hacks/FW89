/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

#define HAL_CAMERA_WIDTH  320
#define HAL_CAMERA_HEIGHT 240
#define HAL_CAMERA_BYTES  (HAL_CAMERA_WIDTH * HAL_CAMERA_HEIGHT * 3 / 2)

/* Exclusive session. The owner alone calls frame and close. A frame stays valid
 * until the next request or close. Always close after a successful open. */
int hal_camera_open(void);
int hal_camera_frame(const uint8_t **planes);
int hal_camera_close(void);
